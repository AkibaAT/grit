class_name StripSceneChild
extends StripSceneBase


func label() -> String:
	return "child of %s, %d" % [super(), first() + last()]
