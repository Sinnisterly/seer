extends Node2D
# Loses one health every second, so a test can see a freeze hold.

signal hurt(amount: int)
const START_LIVES := 3

@export var speed: float = 220.0
@export_enum("Calm", "Angry:7") var mood := 7
var lives := START_LIVES
var big: int = 9007199254740993
var invincible := false
var title := "Hero"
var aim := Vector3(1, 2, 3)
var tint := Color(1, 0.5, 0, 1)
var stats := PlayerStats.new()
var clamped := 5:
	set(value):
		clamped = clampi(value, 0, 10)
var _left := 1.0

func _process(delta: float) -> void:
	_left -= delta
	if _left <= 0.0:
		_left = 1.0
		if not invincible:
			take_damage(1)

func take_damage(amount: int) -> int:
	stats.health -= amount
	hurt.emit(amount)
	return stats.health

func set_god_mode(on: bool) -> void:
	invincible = on

func is_god_mode() -> bool:
	return invincible

func on_debug_pressed() -> void:
	pass

func god_burst(on: bool, power: int, label: String) -> void:
	invincible = on
	lives = power
	title = label

func fly_to(where: Vector2) -> void:
	position = where

func heal() -> void:
	stats.health = stats.max_health

func move_to(where: Vector2) -> Vector2:
	position = where
	return position

func swap_scene() -> void:
	# The player's path changes, its script does not.
	name = "Renamed"

func vanish() -> void:
	queue_free()
