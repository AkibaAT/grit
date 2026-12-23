#pragma once

#include "modules/gdscript/gdscript_parser.h"

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"

// Native code finds lambdas by index, so stubs redeclare them.
struct GritStrippableFunction {
	struct Lambda {
		String name; // Empty if anonymous.
		int captures = 0;
		int parameters = 0; // Without the captures.
		int optional_parameters = 0;
		bool has_rest = false;
		LocalVector<int> lambdas; // Indices of the ones it creates.
	};

	LocalVector<Lambda> lambdas; // In compile order, inner ones first.
	LocalVector<int> roots; // Indices of the ones the body creates.
	PackedStringArray preloads; // The stub loads them before its script compiles.
};

class GritScriptStripper {
	const HashMap<String, GritStrippableFunction> *strippable = nullptr;
	HashSet<String> kept;
	String prefix;
	Vector<String> lines;
	HashMap<String, int> stripped;
	HashMap<String, int> signature_lines;

	void strip_class(const GDScriptParser::ClassNode *p_class, const String &p_class_path);
	void strip_function(const GDScriptParser::FunctionNode *p_function, const String &p_id, const String &p_stub);
	void strip_accessor(const GDScriptParser::FunctionNode *p_accessor, const String &p_class_path, const String &p_stub);
	String stub(const GDScriptParser::DataType &p_type, const GDScriptParser::TypeNode *p_type_node) const;
	String function_stub(const GDScriptParser::FunctionNode *p_function) const;
	String declare_lambdas(const GritStrippableFunction &p_function, const LocalVector<int> &p_lambdas, const PackedStringArray &p_captures, int p_depth) const;
	String declare_preloads(const PackedStringArray &p_paths) const;
	String declare_lambda(const GritStrippableFunction &p_function, int p_lambda, int p_depth) const;
	void set_line(int p_line, const String &p_text);

	Error check(const String &p_path, const String &p_stripped, HashSet<String> &r_failed) const;
	void check_class(const GDScriptParser::ClassNode *p_class, const String &p_class_path, HashSet<String> &r_failed) const;
	void check_function(const GDScriptParser::FunctionNode *p_function, const String &p_class_path, HashSet<String> &r_failed) const;
	bool has_lambdas(const GritStrippableFunction &p_function, const LocalVector<int> &p_lambdas, const GDScriptParser::SuiteNode *p_body, int p_line) const;

public:
	static String function_id(const String &p_class_path, const StringName &p_name);

	Error strip(const String &p_path, const String &p_source, const HashMap<String, GritStrippableFunction> &p_strippable, String &r_stripped);
	// Function ids with the line of their stub.
	const HashMap<String, int> &get_stripped() const { return stripped; }
};
