class_name StripSceneBase
extends Node
## Preloads a scene whose script extends this one.


func first() -> int:
	return 1


func child_label() -> String:
	var child := preload("res://strip_scene.tscn").instantiate()
	var text: String = child.call("label")
	child.free()
	return text


func label() -> String:
	return "base"


func run() -> Array:
	return [first(), child_label(), label(), last()]


func last() -> int:
	return 2
