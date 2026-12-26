extends SceneTree

const PresenceScript = preload("res://scripts/presence.gd")


func _fill_rect(image: Image, x0: int, y0: int, x1: int, y1: int) -> void:
    for y in range(y0, y1):
        for x in range(x0, x1):
            image.set_pixel(x, y, Color.WHITE)


func _initialize() -> void:
    var image := Image.create(100, 100, false, Image.FORMAT_RGBA8)
    image.fill(Color(0.0, 0.0, 0.0, 0.0))

    # A connected avatar silhouette with open gaps between both arms and the
    # torso, plus a gap between the legs. A scanline min/max polygon fills
    # these gaps and incorrectly captures pointer input.
    _fill_rect(image, 20, 15, 80, 25) # shoulders
    _fill_rect(image, 40, 20, 60, 60) # torso
    _fill_rect(image, 10, 25, 25, 60) # left arm
    _fill_rect(image, 75, 25, 90, 60) # right arm
    _fill_rect(image, 40, 55, 47, 95) # left leg
    _fill_rect(image, 53, 55, 60, 95) # right leg
    _fill_rect(image, 45, 5, 55, 10) # detached decorative halo

    var polygon := PresenceScript.build_alpha_passthrough_polygon(
        image,
        Rect2i(Vector2i.ZERO, Vector2i(100, 100)),
        2,
        2,
        0.08
    )
    if polygon.size() < 8:
        push_error("Expected a concave alpha contour; got %d points." % polygon.size())
        quit(1)
        return

    var expected_inside := [
        Vector2(50, 40), # torso
        Vector2(17, 40), # left arm
        Vector2(83, 40), # right arm
        Vector2(43, 75), # left leg
        Vector2(56, 75)  # right leg
    ]
    for point in expected_inside:
        if not Geometry2D.is_point_in_polygon(point, polygon):
            push_error("Opaque avatar point %s is outside the input contour." % point)
            quit(1)
            return

    var expected_passthrough := [
        Vector2(32, 40), # left arm / torso gap
        Vector2(68, 40), # torso / right arm gap
        Vector2(50, 75), # gap between legs
        Vector2(50, 7),  # detached halo is not part of the main silhouette
        Vector2(5, 5)    # outside the avatar
    ]
    for point in expected_passthrough:
        if Geometry2D.is_point_in_polygon(point, polygon):
            push_error("Transparent point %s was included in the input contour." % point)
            quit(1)
            return

    var transparent := Image.create(100, 100, false, Image.FORMAT_RGBA8)
    transparent.fill(Color(0.0, 0.0, 0.0, 0.0))
    var empty_polygon := PresenceScript.build_alpha_passthrough_polygon(
        transparent,
        Rect2i(Vector2i.ZERO, Vector2i(100, 100))
    )
    if not empty_polygon.is_empty():
        push_error("A fully transparent viewport must not produce an input contour.")
        quit(1)
        return

    var outside_polygon := PresenceScript.build_alpha_passthrough_polygon(
        image,
        Rect2i(Vector2i(120, 120), Vector2i(20, 20))
    )
    if not outside_polygon.is_empty():
        push_error("An out-of-bounds scan rectangle must produce no input contour.")
        quit(1)
        return

    var invalid_step_polygon := PresenceScript.build_alpha_passthrough_polygon(
        image,
        Rect2i(Vector2i.ZERO, Vector2i(100, 100)),
        0,
        1
    )
    if not invalid_step_polygon.is_empty():
        push_error("Invalid scan steps must fail closed with an empty contour.")
        quit(1)
        return

    print("PASS: concave alpha contour preserves arm/torso and leg gaps; opaque limbs remain interactive; detached noise excluded")
    quit(0)
