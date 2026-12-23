class_name StripCycleChild
extends StripCycleBase


func label() -> String:
	return "child of %s, %d" % [super(), first() + last()]
