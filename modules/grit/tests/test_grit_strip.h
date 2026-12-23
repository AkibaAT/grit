#pragma once

#include "tests/test_macros.h"

#ifdef TOOLS_ENABLED

#include "grit/editor/grit_script_stripper.h"

#include "core/io/resource_saver.h"
#include "modules/gdscript/gdscript_parser.h"
#include "tests/test_utils.h"

namespace TestGritStrip {

// A return type's node starts at the token before it ("->" of a function, ":" of a property), so its source text is
// not a type name. The stub of a stripped enum function must name the enum alone, also through an inner class.
// No body names `Inner` as a value: the analyzer would load the script from disk to fold it, and there is no file.
static const String ENUM_CODE = String("extends Node\n") +
		"\n" +
		"enum Mode { A, B }\n" +
		"\n" +
		"var current: Mode:\n" +
		"\tget:\n" +
		"\t\treturn Mode.B\n" +
		"\n" +
		"func mode() -> Mode:\n" +
		"\treturn Mode.B\n" +
		"\n" +
		"func inner_kind() -> Inner.Kind:\n" +
		"\treturn 1 as Inner.Kind\n" +
		"\n" +
		"class Inner:\n" +
		"\tenum Kind { X, Y }\n";

TEST_CASE("[Modules][Grit][Strip] A stripped function returning an enum gets a stub that parses") {
	HashMap<String, GritStrippableFunction> strippable;
	strippable.insert("res://enums.gd::mode", GritStrippableFunction());
	strippable.insert("res://enums.gd::inner_kind", GritStrippableFunction());
	strippable.insert("res://enums.gd::@current_getter", GritStrippableFunction());
	GritScriptStripper stripper;
	String stripped;
	REQUIRE(stripper.strip("res://enums.gd", ENUM_CODE, strippable, stripped) == OK);

	CHECK(stripper.get_stripped().size() == 3);
	CHECK_MESSAGE(stripped.count("return 0 as Mode\n") == 2, stripped);
	CHECK_MESSAGE(stripped.count("return 0 as Inner.Kind\n") == 1, stripped);
	GDScriptParser parser;
	CHECK_MESSAGE(parser.parse(stripped, "res://enums.gd", false) == OK, stripped);
}

TEST_CASE("[Modules][Grit][Strip] An untyped override returns what its parent declares") {
	const String code = "extends Control\n"
						"\n"
						"func _init():\n"
						"\tprint(41)\n"
						"func _get_minimum_size():\n"
						"\treturn Vector2(42, 42)\n"
						"func _ready():\n"
						"\tprint(43)\n"
						"func own():\n"
						"\treturn 44\n";
	HashMap<String, GritStrippableFunction> strippable;
	for (const char *name : { "_init", "_get_minimum_size", "_ready", "own" }) {
		strippable.insert("res://override.gd::" + String(name), GritStrippableFunction());
	}
	GritScriptStripper stripper;
	String stripped;
	REQUIRE(stripper.strip("res://override.gd", code, strippable, stripped) == OK);

	const String expected = "extends Control\n"
							"\n"
							"func _init():\n"
							"\tpass\n"
							"func _get_minimum_size():\n"
							"\treturn Vector2()\n"
							"func _ready():\n"
							"\tpass\n"
							"func own():\n"
							"\tpass\n";
	CHECK_MESSAGE(stripped == expected, stripped);
	CHECK(stripper.get_stripped().size() == 4);
}

TEST_CASE("[Modules][Grit][Strip] A stub keeps what its function preloads") {
	const String path = TestUtils::get_temp_path("grit_preload.tres");
	Ref<Resource> resource;
	resource.instantiate();
	REQUIRE(ResourceSaver::save(resource, path) == OK);

	const String preload = "preload(\"" + path + "\")";
	const String code = "static func title() -> String:\n"
						"\tvar resource := " +
			preload + "\n"
					  "\treturn resource.resource_name + \"secret\"\n";
	HashMap<String, GritStrippableFunction> strippable;
	GritStrippableFunction function;
	function.preloads.push_back(path);
	strippable.insert("res://preloads.gd::title", function);
	GritScriptStripper stripper;
	String stripped;
	REQUIRE(stripper.strip("res://preloads.gd", code, strippable, stripped) == OK);

	const String expected = "static func title() -> String:\n"
							"\tvar _grit_r: Array = [" +
			preload + "]; return String()\n\n";
	CHECK_MESSAGE(stripped == expected, stripped);
	CHECK(stripper.get_stripped().has("res://preloads.gd::title"));
}

static GritStrippableFunction::Lambda describe_lambda(const String &p_name, int p_captures, int p_parameters, int p_optional) {
	GritStrippableFunction::Lambda lambda;
	lambda.name = p_name;
	lambda.captures = p_captures;
	lambda.parameters = p_parameters;
	lambda.optional_parameters = p_optional;
	return lambda;
}

TEST_CASE("[Modules][Grit][Strip] A body behind its signature is stripped, and nothing around it") {
	const String code = "extends Node\n"
						"\n"
						"var level: int:\n"
						"\tget: return level + 1 # secret\n"
						"\tset(value): level = value\n"
						"\n"
						"func first() -> int: return 41\n"
						"func second() -> void: var secret := 42; print(secret)\n"
						"static func third(\n"
						"\t\ta: int) -> int: return a * 43\n"
						"func kept() -> int: return 44\n";
	HashMap<String, GritStrippableFunction> strippable;
	for (const char *name : { "@level_getter", "@level_setter", "first", "second", "third" }) {
		strippable.insert("res://lines.gd::" + String(name), GritStrippableFunction());
	}
	GritScriptStripper stripper;
	String stripped;
	REQUIRE(stripper.strip("res://lines.gd", code, strippable, stripped) == OK);

	const String expected = "extends Node\n"
							"\n"
							"var level: int:\n"
							"\tget: return int()\n"
							"\tset(value): pass\n"
							"\n"
							"func first() -> int: return int()\n"
							"func second() -> void: pass\n"
							"static func third(\n"
							"\t\ta: int) -> int: return int()\n"
							"func kept() -> int: return 44\n";
	CHECK_MESSAGE(stripped == expected, stripped);
	CHECK(stripper.get_stripped().size() == 5);
	CHECK(stripper.get_stripped()["res://lines.gd::third"] == 10);
}

static const String LAMBDA_CODE = String("extends Node\n") +
		"\n" +
		"func host(a: int) -> int:\n" +
		"\tvar secret := 7\n" +
		"\tvar outer := func(x, y = secret):\n" +
		"\t\treturn func named(): return [a, secret, x]\n" +
		"\treturn outer.call(1).call().size() + (func(): return secret).call()\n";

TEST_CASE("[Modules][Grit][Strip] A stub declares the lambdas of its body with their captures") {
	GritStrippableFunction host;
	host.lambdas.push_back(describe_lambda("named", 3, 0, 0));
	host.lambdas.push_back(describe_lambda("", 2, 2, 1));
	host.lambdas[1].lambdas.push_back(0);
	host.lambdas.push_back(describe_lambda("", 1, 0, 0));
	host.roots.push_back(1);
	host.roots.push_back(2);
	HashMap<String, GritStrippableFunction> strippable;
	strippable.insert("res://lambdas.gd::host", host);
	GritScriptStripper stripper;
	String stripped;
	// strip() compares the lambdas itself.
	REQUIRE(stripper.strip("res://lambdas.gd", LAMBDA_CODE, strippable, stripped) == OK);
	CHECK(stripper.get_stripped().has("res://lambdas.gd::host"));
	CHECK_MESSAGE(!stripped.contains("secret"), stripped);
	CHECK_MESSAGE(stripped.contains("func named("), stripped);
	CHECK_MESSAGE(stripped.count("\n") == LAMBDA_CODE.count("\n"), stripped);
}

TEST_CASE("[Modules][Grit][Strip] A function keeps its body when its stub cannot match the native code") {
	GritStrippableFunction host;
	host.lambdas.push_back(describe_lambda("not a name", 0, 0, 0));
	host.roots.push_back(0);
	HashMap<String, GritStrippableFunction> strippable;
	strippable.insert("res://lambdas.gd::host", host);
	GritScriptStripper stripper;
	String stripped;
	REQUIRE(stripper.strip("res://lambdas.gd", LAMBDA_CODE, strippable, stripped) == OK);
	CHECK(stripper.get_stripped().is_empty());
	CHECK(stripped == LAMBDA_CODE);
}

}

#endif
