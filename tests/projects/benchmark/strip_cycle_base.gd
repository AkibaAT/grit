class_name StripCycleBase
extends Node
## Creates a script that extends this one.


func first() -> int:
	return 1


func child_label() -> String:
	var child := StripCycleChild.new()
	var text := child.label()
	child.free()
	return text


func label() -> String:
	return "base"


func run() -> Array:
	return [first(), child_label(), label(), last()]


func last() -> int:
	return 2
