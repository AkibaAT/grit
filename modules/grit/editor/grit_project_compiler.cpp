#include "grit_project_compiler.h"

#include "grit_script_stripper.h"

#include "grit/compiler/grit_recording_code_generator.h"
#include "grit/compiler/grit_source_writer.h"

#include "modules/gdscript/gdscript.h"
#include "modules/gdscript/gdscript_cache.h"
#include "modules/gdscript/gdscript_parser.h"

#include "core/crypto/crypto_core.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"

static constexpr const char *GRIT_FORMAT_VERSION = "grit-format-7";

void GritProjectCompiler::collect_files(const HashSet<String> &p_paths, Vector<String> &r_scripts, Vector<String> &r_resources) {
	for (const String &path : p_paths) {
		const String extension = path.get_extension();
		if (extension == "gd") {
			r_scripts.push_back(path);
		} else if (extension == "tscn" || extension == "scn" || extension == "tres" || extension == "res") {
			r_resources.push_back(path);
		}
	}
}

bool GritProjectCompiler::may_contain_builtin_scripts(const String &p_path) {
	const Vector<uint8_t> content = FileAccess::get_file_as_bytes(p_path);
	const String extension = p_path.get_extension();
	const CharString marker = String(extension == "tscn" || extension == "tres" ? "type=\"GDScript\"" : "GDScript").utf8();
	const int marker_length = marker.length();
	const uint8_t *bytes = content.ptr();
	for (int i = 0; i + marker_length <= content.size(); i++) {
		if (memcmp(bytes + i, marker.get_data(), marker_length) == 0) {
			return true;
		}
	}
	return false;
}

void GritProjectCompiler::collect_builtin_scripts(const Variant &p_value, const String &p_owner_path, HashSet<const Object *> &r_visited, Vector<ScriptSource> &r_sources) {
	switch (p_value.get_type()) {
		case Variant::OBJECT: {
			const Ref<Resource> resource = p_value;
			if (resource.is_null() || r_visited.has(resource.ptr())) {
				return;
			}
			r_visited.insert(resource.ptr());
			const String path = resource->get_path();
			const bool is_owned = path == p_owner_path || path.begins_with(p_owner_path + "::");
			const Ref<GDScript> script = resource;
			if (script.is_valid()) {
				if (is_owned && path != p_owner_path) {
					ScriptSource source;
					source.path = path;
					source.code = script->get_source_code();
					source.script = script;
					r_sources.push_back(source);
				}
				return;
			}
			if (!path.is_empty() && !is_owned) {
				return;
			}
			List<PropertyInfo> properties;
			resource->get_property_list(&properties);
			for (const PropertyInfo &property : properties) {
				if (property.usage & PROPERTY_USAGE_STORAGE) {
					collect_builtin_scripts(resource->get(property.name), p_owner_path, r_visited, r_sources);
				}
			}
		} break;
		case Variant::ARRAY: {
			const Array array = p_value;
			for (int i = 0; i < array.size(); i++) {
				collect_builtin_scripts(array[i], p_owner_path, r_visited, r_sources);
			}
		} break;
		case Variant::DICTIONARY: {
			const Dictionary dictionary = p_value;
			for (const KeyValue<Variant, Variant> &entry : dictionary) {
				collect_builtin_scripts(entry.key, p_owner_path, r_visited, r_sources);
				collect_builtin_scripts(entry.value, p_owner_path, r_visited, r_sources);
			}
		} break;
		default:
			break;
	}
}

String GritProjectCompiler::compute_fingerprint(const Vector<ScriptSource> &p_sources, bool p_strip) {
	CryptoCore::SHA256Context context;
	context.start();

	const CharString version = (String(GRIT_FORMAT_VERSION) + (p_strip ? "\nstripped" : "")).utf8();
	context.update(reinterpret_cast<const uint8_t *>(version.get_data()), version.length());
	for (const ScriptSource &source : p_sources) {
		const CharString header = vformat("\n%s\n%d\n", source.path, source.code.length()).utf8();
		const CharString code = source.code.utf8();
		context.update(reinterpret_cast<const uint8_t *>(header.get_data()), header.length());
		context.update(reinterpret_cast<const uint8_t *>(code.get_data()), code.length());
	}

	unsigned char hash[32];
	context.finish(hash);
	return String::hex_encode_buffer(hash, 32);
}

static bool is_lambda(const GritFunction &p_function) {
	return p_function.registry_key.contains(">");
}

// Rebuilds the lambda tree; r_first skips those in default arguments.
bool GritProjectCompiler::describe_lambdas(const LocalVector<GritFunction> &p_functions, uint32_t p_root, GritStrippableFunction &r_function, uint32_t &r_first) {
	const GritFunction &root = p_functions[p_root];
	LocalVector<GritStrippableFunction::Lambda> lambdas;
	LocalVector<int> open;
	const auto take = [&](const GritFunction &p_creator, LocalVector<int> &r_taken) {
		const uint32_t count = p_creator.lambda_captures.size();
		if (open.size() < count) {
			return false;
		}
		for (uint32_t i = 0; i < count; i++) {
			const int lambda = open[open.size() - count + i];
			lambdas[lambda].captures = p_creator.lambda_captures[i];
			lambdas[lambda].parameters -= lambdas[lambda].captures;
			r_taken.push_back(lambda);
		}
		open.resize(open.size() - count);
		return true;
	};

	for (uint32_t i = p_root + 1; i < p_functions.size() && is_lambda(p_functions[i]); i++) {
		const GritFunction &function = p_functions[i];
		if (!function.is_supported()) {
			return false;
		}
		GritStrippableFunction::Lambda lambda;
		const String name = function.name;
		lambda.name = name.begins_with("<") ? String() : name;
		lambda.parameters = function.parameter_count;
		lambda.optional_parameters = function.optional_parameter_count;
		lambda.has_rest = function.rest_variable >= 0;
		if (!take(function, lambda.lambdas)) {
			return false;
		}
		open.push_back(lambdas.size());
		lambdas.push_back(lambda);
	}
	LocalVector<int> roots;
	if (!take(root, roots) || !open.is_empty()) {
		return false;
	}

	const int signature_lambdas = root.default_argument_lambda_count > 0 ? roots[root.default_argument_lambda_count - 1] + 1 : 0;
	r_first = p_root + 1 + signature_lambdas;
	for (uint32_t i = root.default_argument_lambda_count; i < roots.size(); i++) {
		r_function.roots.push_back(roots[i] - signature_lambdas);
	}
	for (uint32_t i = signature_lambdas; i < lambdas.size(); i++) {
		for (int &lambda : lambdas[i].lambdas) {
			lambda -= signature_lambdas;
		}
		r_function.lambdas.push_back(lambdas[i]);
	}
	return true;
}

HashMap<String, GritStrippableFunction> GritProjectCompiler::strippable_functions(const LocalVector<GritFunction> &p_functions) {
	HashMap<String, GritStrippableFunction> strippable;
	for (uint32_t i = 0; i < p_functions.size(); i++) {
		const GritFunction &function = p_functions[i];
		const String name = function.name;
		const bool is_accessor = name.begins_with("@") && (name.ends_with("_setter") || name.ends_with("_getter"));
		if (is_lambda(function) || !function.is_supported() || (name.begins_with("@") && !is_accessor)) {
			continue;
		}
		GritStrippableFunction description;
		uint32_t first = 0;
		if (describe_lambdas(p_functions, i, description, first)) {
			description.preloads = function.preloads;
			for (uint32_t j = i + 1; j < p_functions.size() && is_lambda(p_functions[j]); j++) {
				for (const String &path : p_functions[j].preloads) {
					if (!description.preloads.has(path)) {
						description.preloads.push_back(path);
					}
				}
			}
			strippable.insert(GritScriptStripper::function_id(function.class_path, function.name), description);
		}
	}
	return strippable;
}

// Lambdas take the key and signature their stub compiles to.
int GritProjectCompiler::mark_stripped(const HashMap<String, int> &p_stripped, LocalVector<GritFunction> &r_functions) {
	int count = 0;
	for (uint32_t i = 0; i < r_functions.size(); i++) {
		const int *line = is_lambda(r_functions[i]) ? nullptr : p_stripped.getptr(GritScriptStripper::function_id(r_functions[i].class_path, r_functions[i].name));
		if (!line) {
			continue;
		}
		GritStrippableFunction description;
		uint32_t first = 0;
		if (!describe_lambdas(r_functions, i, description, first)) {
			continue;
		}
		r_functions[i].is_stripped = true;
		count++;

		HashMap<String, int> ordinals;
		for (uint32_t j = i + 1; j < r_functions.size() && is_lambda(r_functions[j]); j++) {
			GritFunction &lambda = r_functions[j];
			const int lambda_line = j < first ? lambda.initial_line : *line;
			const int ordinal = ordinals[vformat("%s:%d", lambda.name, lambda_line)]++;
			lambda.registry_key = GritRegistry::make_lambda_key(r_functions[i].registry_key, lambda.name, lambda_line, ordinal);
			if (j < first) {
				continue;
			}
			GritFunctionSignature signature;
			signature.is_static = lambda.signature.begins_with("static ");
			signature.parameter_types.resize(lambda.parameter_count);
			signature.optional_parameter_count = lambda.optional_parameter_count;
			lambda.signature = signature.describe();
			lambda.restores_types = true;
			lambda.is_stripped = true;
			count++;
		}
	}
	return count;
}

// Abstract functions have no code to run.
static void collect_abstract_functions(const GDScriptParser::ClassNode *p_class, const String &p_class_path, HashSet<String> &r_functions) {
	for (const GDScriptParser::ClassNode::Member &member : p_class->members) {
		if (member.type == GDScriptParser::ClassNode::Member::CLASS) {
			collect_abstract_functions(member.m_class, p_class_path + "::" + String(member.m_class->identifier->name), r_functions);
		} else if (member.type == GDScriptParser::ClassNode::Member::FUNCTION) {
			for (const GDScriptParser::AnnotationNode *annotation : member.function->annotations) {
				if (annotation->name == SNAME("@abstract")) {
					r_functions.insert(GritScriptStripper::function_id(p_class_path, member.function->identifier->name));
				}
			}
		}
	}
}

static void collect_untyped_returns(const GDScriptParser::ClassNode *p_class, const String &p_class_path, GritScriptRecording &r_recording) {
	for (const GDScriptParser::ClassNode::Member &member : p_class->members) {
		if (member.type == GDScriptParser::ClassNode::Member::CLASS) {
			collect_untyped_returns(member.m_class, p_class_path + "::" + String(member.m_class->identifier->name), r_recording);
			continue;
		}
		if (member.type != GDScriptParser::ClassNode::Member::FUNCTION || member.function->return_type != nullptr) {
			continue;
		}
		const StringName &name = member.function->identifier->name;
		if (name != GDScriptLanguage::get_singleton()->strings._init && name != GDScriptLanguage::get_singleton()->strings._static_init) {
			r_recording.add_untyped_return(p_class_path, name);
		}
	}
}

static String normalize_newlines(const String &p_source) {
	return p_source.replace("\r\n", "\n").replace("\r", "\n");
}

Error GritProjectCompiler::compile_script(const ScriptSource &p_source, LocalVector<GritFunction> &r_functions) {
	Error error = OK;
	Ref<GDScript> script = p_source.script;
	if (script.is_null()) {
		script = GDScriptCache::get_full_script(p_source.path, error);
		if (error != OK || script.is_null()) {
			ERR_PRINT(vformat("Grit: could not load \"%s\".", p_source.path));
			return error != OK ? error : ERR_CANT_OPEN;
		}
		if (normalize_newlines(script->get_source_code()) != normalize_newlines(p_source.code)) {
			ERR_PRINT(vformat("Grit: \"%s\" has unsaved changes. Save all scripts before exporting.", p_source.path));
			return ERR_FILE_CANT_READ;
		}
	}

	GritScriptRecording recording(script.ptr());
	HashSet<String> abstract_functions;
	GDScriptParser parser;
	if (parser.parse(p_source.code, p_source.path, false) == OK) {
		collect_abstract_functions(parser.get_tree(), p_source.path, abstract_functions);
		collect_untyped_returns(parser.get_tree(), p_source.path, recording);
	}
	error = script->reload(true);
	if (error != OK) {
		ERR_PRINT(vformat("Grit: could not compile \"%s\".", p_source.path));
		return error;
	}
	for (const GritFunction &function : recording.functions) {
		if (!abstract_functions.has(GritScriptStripper::function_id(function.class_path, function.name))) {
			r_functions.push_back(function);
		}
	}
	return OK;
}

Error GritProjectCompiler::compile(const HashSet<String> &p_paths, const String &p_output_directory, bool p_strip, Report &r_report) {
	Vector<String> script_paths;
	Vector<String> resource_paths;
	collect_files(p_paths, script_paths, resource_paths);
	resource_paths.sort();

	Vector<ScriptSource> sources;
	for (const String &path : script_paths) {
		Error error = OK;
		ScriptSource source;
		source.path = path;
		source.code = FileAccess::get_file_as_string(path, &error);
		ERR_FAIL_COND_V_MSG(error != OK, error, vformat("Grit: could not read \"%s\".", path));
		sources.push_back(source);
	}

	Vector<Ref<Resource>> resources;
	for (const String &path : resource_paths) {
		if (!may_contain_builtin_scripts(path)) {
			continue;
		}
		const Ref<Resource> resource = ResourceLoader::load(path, "", ResourceFormatLoader::CACHE_MODE_IGNORE);
		ERR_FAIL_COND_V_MSG(resource.is_null(), ERR_CANT_OPEN, vformat("Grit: could not load \"%s\" to find its built-in scripts.", path));
		resources.push_back(resource);
		HashSet<const Object *> visited;
		collect_builtin_scripts(resource, path, visited, sources);
	}
	sources.sort();

	r_report = Report();
	r_report.fingerprint = compute_fingerprint(sources, p_strip);
	r_report.script_count = sources.size();

	GritSourceWriter writer;
	for (const ScriptSource &source : sources) {
		LocalVector<GritFunction> functions;
		const Error error = compile_script(source, functions);
		if (error != OK) {
			return error;
		}
		if (p_strip) {
			GritScriptStripper stripper;
			String stripped;
			const Error strip_error = stripper.strip(source.path, source.code, strippable_functions(functions), stripped);
			ERR_FAIL_COND_V_MSG(strip_error != OK, strip_error, vformat("Grit: could not strip \"%s\".", source.path));
			r_report.stripped_function_count += mark_stripped(stripper.get_stripped(), functions);
			r_report.stripped_sources.insert(source.path, stripped);
		}

		for (const GritFunction &function : functions) {
			r_report.function_count++;
			if (function.is_supported()) {
				writer.add_function(function);
			} else {
				print_line(vformat("Grit: %s::%s stays in the GDScript VM: %s.", source.path, function.name, function.unsupported_reason));
			}
		}
	}
	r_report.native_function_count = writer.get_function_count();

	Error error = writer.write(p_output_directory, r_report.fingerprint, p_strip);
	if (error != OK) {
		return error;
	}
	error = GritSourceWriter::write_fingerprint(r_report.fingerprint);
	if (error != OK) {
		return error;
	}

	print_line(vformat("Grit: %d of %d functions in %d scripts compiled to native code.", r_report.native_function_count, r_report.function_count, r_report.script_count));
	if (p_strip) {
		print_line(vformat("Grit: stripped the bodies of %d functions from the exported scripts.", r_report.stripped_function_count));
	}
	return OK;
}
