extends RefCounted
## Functions whose stubs hold more than a single return.

enum Mode { OFF, ON }

const Helper := preload("res://inner_checks.gd")

var offset := 3
var doubled: int:
	get: return offset * 2
	set(value): offset = value / 2
var mode := Mode.ON:
	get: return mode
var picked: Array:
	get:
		return [1, 2, 3, 4, 5, 6].filter(func(x: int) -> bool: return x > offset)


@abstract class Shape:
	@abstract func area() -> float

	@abstract func label() -> String

	func describe() -> String: return "%s %.1f" % [label(), area()]


class Square:
	extends Shape

	var side := 2.0

	func area() -> float: return side * side

	func label() -> String:
		return "square"


class Named:
	func _to_string():
		return "named"


func one_line(a: int, b := 2) -> int: return a * b
static func one_line_static(text: String) -> String: var twice := text + text; return twice
func spread(
		first: int,
		second: int) -> int: return first - second


func captures() -> Array:
	var base := 10
	var words: Array[String] = ["a", "b"]
	var results := []
	for index in 3:
		var add := func(x: int, extra := base, last: int = index) -> int: return x + extra + last + offset
		results.append([add.call(1), add.call(1, 2), add.call(1, 2, 3), add.get_argument_count()])
	var three := func(a):
		var middle = a * base
		return func(b):
			return func(c): return [a, b, c, middle, base, words, offset]
	results.append(three.call(2).call("b").call(4.5))
	match [base, words]:
		[var number, var list]:
			results.append((func(): return [list, number]).call())
	return results


func order() -> Array:
	var limit := 2
	var values := [1, 2, 3, 4]
	var flag := values.size() > limit
	return [
		values.map(func(x): return x * limit).filter(func(x): return x > limit).reduce(func(sum, x): return sum + x, 0),
		(func(): return "yes") if flag else (func(): return "no"),
		{"key": func(): return limit, func(): return "as a key": 1}.size(),
	].map(func(x): return x.call() if x is Callable else x)


func names() -> Array:
	var named := func shout(text: String, ...others: Array) -> String: return text.to_upper() + str(others)
	var plain := func(): return offset
	return [str(named), named.call("hey", 1, 2), named.get_argument_count(), str(plain), plain.get_method()]


func types() -> Array:
	const Local := preload("res://compute.gd")
	var results := []
	var own := func(shape: Shape) -> String: return shape.describe()
	var other := func(counter: Helper.Counter) -> int: return counter.value
	var local := func(compute: Local) -> bool: return compute != null
	var numbers := func(list: Array[int]) -> int: return list.size()
	var table := func(map: Dictionary[String, int]) -> Array: return map.keys()
	var state := func(value: Mode) -> int: return value + 1
	results.append(own.call(Square.new()))
	results.append(other.call(Helper.Counter.new(7)))
	results.append(local.call(Local.new()))
	results.append(numbers.call([1, 2] as Array[int]))
	results.append(table.call({"one": 1} as Dictionary[String, int]))
	results.append(state.call(Mode.ON))
	# A value of the wrong type never reaches the lambda.
	for callable: Callable in [own, other, local, numbers, table]:
		var reached := []
		var guarded := func(value: Shape) -> void: reached.append(value)
		guarded.callv([RefCounted.new()])
		results.append([callable.callv([RefCounted.new()]), reached.size()])
	return results


func with_default(values: Array, action: Callable = func(x): return x + 100) -> Array:
	var seen := []
	values.map(func(x): seen.append(action.call(x)))
	return seen


func one_line_default(action: Callable = func(): return "default") -> Array: return [1].map(func(_x): return action.call())


static func from_static(count: int) -> Array:
	return range(count).map(func(x): return (func(): return x * count).call())


func run() -> Array:
	doubled = 8
	return [
		doubled,
		mode,
		picked,
		Square.new().describe(),
		one_line(4),
		one_line_static("ab"),
		spread(5, 3),
		captures(),
		order(),
		names(),
		types(),
		with_default([1, 2]),
		with_default([1, 2], func(x): return -x),
		one_line_default(),
		from_static(3),
		str(Named.new()),
	]
