#pragma once

#include <array>
#include <cstdint>

namespace liuguang::ui {

struct Vec2f {
    float x = 0.0f;
    float y = 0.0f;
};

struct ColorRGBA {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

struct SmearParams {
    float caret_width     = 2.2f;
    float lead_stiffness  = 34.0f;
    float trail_stiffness = 11.5f;
    float skew            = 0.18f;
    float flow_speed      = 0.28f;
};

// 4-corner spring-physics Smear Cursor matching the 流光蓝紫 interactive preview.
class SmearCursor {
public:
    void Configure(const SmearParams& params);
    void SetTargetRect(float left, float top, float bottom, bool snap = false);
    void Update(float dt_seconds);

    // Polygon order: tl -> tr -> br -> bl
    std::array<Vec2f, 4> GetQuad() const { return {tl_, tr_, br_, bl_}; }
    bool IsMovingRight() const { return moving_right_; }
    float GetStretchAmount() const { return stretch_; }
    float GetBreatheAlpha() const { return breathe_; }
    float GetMotionAlpha() const { return motion_alpha_; }
    bool IsIdleHidden() const { return !always_visible_ && motion_alpha_ <= 0.01f; }
    void SetAlwaysVisible(bool v) { always_visible_ = v; }

    // Smooth periodic Blue-Purple flowing color palette (t wrapped in [0, 1))
    // prism_mode = false -> 蓝紫柔光; prism_mode = true -> 幻彩蓝紫
    static ColorRGBA SampleBluePurpleFlow(float t, bool dark_scene = true, float alpha = 1.0f, bool prism_mode = false);

private:
    static float ExpLerp(float curr, float target, float rate, float dt);

    SmearParams params_{};
    bool initialized_  = false;
    bool moving_right_ = true;

    float target_left_   = 0.0f;
    float target_top_    = 0.0f;
    float target_bottom_ = 24.0f;

    Vec2f tl_{};
    Vec2f tr_{};
    Vec2f bl_{};
    Vec2f br_{};

    float idle_time_      = 0.0f;
    float stretch_        = 0.0f;
    float breathe_        = 1.0f;
    float motion_alpha_   = 0.0f;
    bool  always_visible_ = false;
};

} // namespace liuguang::ui
