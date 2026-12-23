#include "grit_script_stripper.h"

#include "grit/grit_godot_compat.h"

#include "modules/gdscript/gdscript_analyzer.h"

String GritScriptStripper::function_id(const String &p_class_path, const StringName &p_name) {
	return p_class_path + "::" + String(p_name);
}

void GritScriptStripper::set_line(int p_line, const String &p_text) {
	const String &original = lines[p_line - 1];
	lines.write[p_line - 1] = original.ends_with("\r") ? p_text + "\r" : p_text;
}

String GritScriptStripper::stub(const GDScriptParser::DataType &p_type, const GDScriptParser::TypeNode *p_type_node) const {
	switch (p_type.kind) {
		case GDScriptParser::DataType::BUILTIN:
			switch (p_type.builtin_type) {
				case Variant::NIL:
					return "pass";
				case Variant::ARRAY:
					return "return []";
				case Variant::DICTIONARY:
					return "return {}";
				default:
					return "return " + Variant::get_type_name(p_type.builtin_type) + "()";
			}
		case GDScriptParser::DataType::ENUM: {
			if (!p_type_node) {
				return "return 0"; // An inferred enum has no name to cast to.
			}
			String type_text;
			for (const GDScriptParser::IdentifierNode *identifier : p_type_node->type_chain) {
				if (!type_text.is_empty()) {
					type_text += ".";
				}
				type_text += String(identifier->name);
			}
			return type_text.is_empty() ? String() : "return 0 as " + type_text;
		}
		case GDScriptParser::DataType::NATIVE:
		case GDScriptParser::DataType::SCRIPT:
		case GDScriptParser::DataType::CLASS:
		case GDScriptParser::DataType::VARIANT:
			return "return null";
		default:
			return String();
	}
}

String GritScriptStripper::function_stub(const GDScriptParser::FunctionNode *p_function) const {
	const GDScriptParser::TypeNode *return_type = p_function->return_type;
#if GRIT_GODOT_AT_LEAST(4, 8)
	const GDScriptParser::DataType type = return_type ? return_type->resolved_type : p_function->return_type_constraint;
#else
	const GDScriptParser::DataType type = return_type ? return_type->get_datatype() : p_function->get_datatype();
#endif
	if (return_type) {
		return stub(type, return_type);
	}
	// An untyped override has the return type of its parent.
	const bool is_constructor = p_function->identifier->name == GDScriptLanguage::get_singleton()->strings._init;
	return type.is_hard_type() && !is_constructor ? stub(type, nullptr) : String("pass");
}

void GritScriptStripper::strip_function(const GDScriptParser::FunctionNode *p_function, const String &p_id, const String &p_stub) {
	const GDScriptParser::SuiteNode *body = p_function->body;
	if (!body || body->statements.is_empty() || body->start_line < 1 || body->end_line > lines.size() || body->start_line > body->end_line) {
		return;
	}
	// A body may start behind its signature.
	const String &first_line = lines[body->start_line - 1];
	const int body_start = body->start_column - 1;
	if (body_start < 0 || body_start > first_line.length()) {
		return;
	}
	const String signature = first_line.substr(0, body_start);
	if (!signature.strip_edges().is_empty() && !signature.strip_edges().ends_with(":")) {
		return;
	}
	if (p_stub.is_empty()) {
		return;
	}

	const GritStrippableFunction &function = strippable->get(p_id);
	set_line(body->start_line, signature + declare_preloads(function.preloads) + declare_lambdas(function, function.roots, PackedStringArray(), 0) + p_stub);
	for (int line = body->start_line + 1; line <= body->end_line; line++) {
		set_line(line, String());
	}
	stripped.insert(p_id, body->start_line);
	signature_lines.insert(p_id, p_function->start_line);
}

String GritScriptStripper::declare_preloads(const PackedStringArray &p_paths) const {
	if (p_paths.is_empty()) {
		return String();
	}
	PackedStringArray elements;
	for (const String &path : p_paths) {
		elements.push_back("preload(\"" + path.c_escape() + "\")");
	}
	return vformat("var %sr: Array = [", prefix) + String(", ").join(elements) + "]; ";
}

// Each block declares what its lambdas capture, so counts match.
String GritScriptStripper::declare_lambdas(const GritStrippableFunction &p_function, const LocalVector<int> &p_lambdas, const PackedStringArray &p_captures, int p_depth) const {
	if (p_lambdas.is_empty() && p_captures.is_empty()) {
		return String();
	}
	int capture_count = 0;
	for (const int lambda : p_lambdas) {
		capture_count = MAX(capture_count, p_function.lambdas[lambda].captures);
	}
	String text;
	for (int i = 0; i < capture_count; i++) {
		text += vformat("var %sc%d_%d: Variant = null; ", prefix, p_depth, i);
	}
	PackedStringArray elements = p_captures;
	for (const int lambda : p_lambdas) {
		elements.push_back(declare_lambda(p_function, lambda, p_depth));
	}
	return text + vformat("var %sl%d: Array = [", prefix, p_depth) + String(", ").join(elements) + "]; ";
}

String GritScriptStripper::declare_lambda(const GritStrippableFunction &p_function, int p_lambda, int p_depth) const {
	const GritStrippableFunction::Lambda &lambda = p_function.lambdas[p_lambda];
	PackedStringArray parameters;
	for (int i = 0; i < lambda.parameters; i++) {
		const bool is_optional = i >= lambda.parameters - lambda.optional_parameters;
		parameters.push_back(vformat("%sp%d_%d: Variant", prefix, p_depth, i) + (is_optional ? " = null" : ""));
	}
	if (lambda.has_rest) {
		parameters.push_back(vformat("...%sr%d: Array", prefix, p_depth));
	}
	PackedStringArray captures;
	for (int i = 0; i < lambda.captures; i++) {
		captures.push_back(vformat("%sc%d_%d", prefix, p_depth, i));
	}
	return "func" + (lambda.name.is_empty() ? String() : " " + lambda.name) + "(" + String(", ").join(parameters) + ") -> Variant: " + declare_lambdas(p_function, lambda.lambdas, captures, p_depth + 1) + "return null";
}

void GritScriptStripper::strip_accessor(const GDScriptParser::FunctionNode *p_accessor, const String &p_class_path, const String &p_stub) {
	if (!p_accessor || !p_accessor->identifier) {
		return;
	}
	const String id = function_id(p_class_path, p_accessor->identifier->name);
	if (strippable->has(id) && !kept.has(id)) {
		strip_function(p_accessor, id, p_stub);
	}
}

void GritScriptStripper::strip_class(const GDScriptParser::ClassNode *p_class, const String &p_class_path) {
	for (const GDScriptParser::ClassNode::Member &member : p_class->members) {
		switch (member.type) {
			case GDScriptParser::ClassNode::Member::FUNCTION: {
				const String id = function_id(p_class_path, member.function->identifier->name);
				if (strippable->has(id) && !kept.has(id)) {
					strip_function(member.function, id, function_stub(member.function));
				}
			} break;
			case GDScriptParser::ClassNode::Member::VARIABLE: {
				const GDScriptParser::VariableNode *variable = member.variable;
				if (variable->property == GDScriptParser::VariableNode::PROP_INLINE) {
					strip_accessor(variable->setter, p_class_path, "pass");
#if GRIT_GODOT_AT_LEAST(4, 8)
					strip_accessor(variable->getter, p_class_path, stub(variable->type_constraint, variable->datatype_specifier));
#else
					strip_accessor(variable->getter, p_class_path, stub(variable->get_datatype(), variable->datatype_specifier));
#endif
				}
			} break;
			case GDScriptParser::ClassNode::Member::CLASS:
				strip_class(member.m_class, p_class_path + "::" + String(member.m_class->identifier->name));
				break;
			default:
				break;
		}
	}
}

bool GritScriptStripper::has_lambdas(const GritStrippableFunction &p_function, const LocalVector<int> &p_lambdas, const GDScriptParser::SuiteNode *p_body, int p_line) const {
	LocalVector<const GDScriptParser::LambdaNode *> found;
	for (const GDScriptParser::Node *statement : p_body->statements) {
		if (statement->type != GDScriptParser::Node::VARIABLE) {
			continue;
		}
		const GDScriptParser::ExpressionNode *initializer = static_cast<const GDScriptParser::VariableNode *>(statement)->initializer;
		if (!initializer || initializer->type != GDScriptParser::Node::ARRAY) {
			continue;
		}
		for (const GDScriptParser::ExpressionNode *element : static_cast<const GDScriptParser::ArrayNode *>(initializer)->elements) {
			if (element->type == GDScriptParser::Node::LAMBDA) {
				found.push_back(static_cast<const GDScriptParser::LambdaNode *>(element));
			}
		}
	}
	if (found.size() != p_lambdas.size()) {
		return false;
	}
	for (uint32_t i = 0; i < found.size(); i++) {
		const GritStrippableFunction::Lambda &lambda = p_function.lambdas[p_lambdas[i]];
		const GDScriptParser::FunctionNode *function = found[i]->function;
		const String name = function->identifier ? String(function->identifier->name) : String();
		// The analyzer puts captures before the parameters.
		if (int(found[i]->captures.size()) != lambda.captures || int(function->parameters.size()) != lambda.captures + lambda.parameters) {
			return false;
		}
		if (function->start_line != p_line || name != lambda.name || function->is_vararg() != lambda.has_rest) {
			return false;
		}
		if (!has_lambdas(p_function, lambda.lambdas, function->body, p_line)) {
			return false;
		}
	}
	return true;
}

void GritScriptStripper::check_function(const GDScriptParser::FunctionNode *p_function, const String &p_class_path, HashSet<String> &r_failed) const {
	if (!p_function || !p_function->identifier) {
		return;
	}
	const String id = function_id(p_class_path, p_function->identifier->name);
	const int *line = stripped.getptr(id);
	if (line && !has_lambdas(strippable->get(id), strippable->get(id).roots, p_function->body, *line)) {
		r_failed.insert(id);
	}
}

void GritScriptStripper::check_class(const GDScriptParser::ClassNode *p_class, const String &p_class_path, HashSet<String> &r_failed) const {
	for (const GDScriptParser::ClassNode::Member &member : p_class->members) {
		switch (member.type) {
			case GDScriptParser::ClassNode::Member::FUNCTION:
				check_function(member.function, p_class_path, r_failed);
				break;
			case GDScriptParser::ClassNode::Member::VARIABLE:
				if (member.variable->property == GDScriptParser::VariableNode::PROP_INLINE) {
					check_function(member.variable->setter, p_class_path, r_failed);
					check_function(member.variable->getter, p_class_path, r_failed);
				}
				break;
			case GDScriptParser::ClassNode::Member::CLASS:
				check_class(member.m_class, p_class_path + "::" + String(member.m_class->identifier->name), r_failed);
				break;
			default:
				break;
		}
	}
}

// A bad stub would only fail in the exported game.
Error GritScriptStripper::check(const String &p_path, const String &p_stripped, HashSet<String> &r_failed) const {
	GDScriptParser parser;
	Error error = parser.parse(p_stripped, p_path, false);
	if (error == OK) {
		GDScriptAnalyzer analyzer(&parser);
		error = analyzer.analyze();
		if (error == OK) {
			check_class(parser.get_tree(), p_path, r_failed);
			return OK;
		}
	}

	bool is_clean = true;
	for (const GDScriptParser::ParserError &parser_error : parser.get_errors()) {
		// Export templates have no warnings.
		if (parser_error.message.ends_with("(Warning treated as error.)")) {
			continue;
		}
		is_clean = false;
		print_line(vformat("Grit: the stubs of \"%s\" do not compile: %s (line %d)", p_path, parser_error.message, parser_error.start_line));
		for (const KeyValue<String, int> &entry : stripped) {
			if (signature_lines[entry.key] <= parser_error.start_line && parser_error.start_line <= entry.value) {
				r_failed.insert(entry.key);
			}
		}
	}
	if (!is_clean && r_failed.is_empty()) {
		if (stripped.is_empty()) {
			return error;
		}
		for (const KeyValue<String, int> &entry : stripped) {
			r_failed.insert(entry.key);
		}
	}
	if (is_clean) {
		check_class(parser.get_tree(), p_path, r_failed);
	}
	return OK;
}

Error GritScriptStripper::strip(const String &p_path, const String &p_source, const HashMap<String, GritStrippableFunction> &p_strippable, String &r_stripped) {
	strippable = &p_strippable;
	kept.clear();
	prefix = "_grit_";
	while (p_source.contains(prefix)) {
		prefix += "_";
	}

	GDScriptParser parser;
	Error error = parser.parse(p_source, p_path, false);
	if (error != OK) {
		return error;
	}
	GDScriptAnalyzer analyzer(&parser);
	error = analyzer.analyze();
	if (error != OK) {
		return error;
	}

	while (true) {
		stripped.clear();
		signature_lines.clear();
		lines = p_source.split("\n");
		strip_class(parser.get_tree(), p_path);
		r_stripped = String("\n").join(lines);

		HashSet<String> failed;
		error = check(p_path, r_stripped, failed);
		if (error != OK || failed.is_empty()) {
			return error;
		}
		for (const String &id : failed) {
			print_line(vformat("Grit: %s keeps its body, its stub does not match.", id));
			kept.insert(id);
		}
	}
}
