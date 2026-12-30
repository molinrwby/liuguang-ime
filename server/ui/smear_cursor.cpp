#include "server/ui/smear_cursor.hpp"

#include <algorithm>
#include <cmath>

namespace liuguang::ui {

void SmearCursor::Configure(const SmearParams& params) {
    params_ = params;
}

float SmearCursor::ExpLerp(float curr, float target, float rate, float dt) {
    const float factor = 1.0f - std::exp(-rate * dt);
    return curr + (target - curr) * factor;
}

void SmearCursor::SetTargetRect(float left, float top, float bottom, bool snap) {
    if (std::fabs(left - target_left_) > 0.5f) {
        moving_right_ = (left >= target_left_);
    }

    target_left_   = left;
    target_top_    = top;
    target_bottom_ = (bottom > top) ? bottom : (top + 24.0f);

    if (!initialized_ || snap) {
        tl_ = {target_left_, target_top_};
        tr_ = {target_left_ + params_.caret_width, target_top_};
        bl_ = {target_left_, target_bottom_};
        br_ = {target_left_ + params_.caret_width, target_bottom_};
        initialized_ = true;
        idle_time_ = always_visible_ ? 0.0f : 1.0f;
        motion_alpha_ = always_visible_ ? 1.0f : 0.0f;
    } else if (std::fabs(left - tl_.x) > 1.0f || std::fabs(top - tl_.y) > 1.0f) {
        idle_time_ = 0.0f;
        motion_alpha_ = 1.0f;
    }
}

void SmearCursor::Update(float dt_seconds) {
    if (!initialized_) return;

    const float dt = std::clamp(dt_seconds, 0.001f, 0.05f);
    const float t_tr_x = target_left_ + params_.caret_width;

    const float center_x = (tl_.x + tr_.x + bl_.x + br_.x) * 0.25f;
    const float dx_total = (target_left_ + params_.caret_width * 0.5f) - center_x;
    const bool right_dir = (std::fabs(dx_total) > 0.8f) ? (dx_total > 0.0f) : moving_right_;
    moving_right_ = right_dir;

    const float lead_top  = params_.lead_stiffness;
    const float lead_bot  = params_.lead_stiffness * (1.0f - params_.skew * 0.45f);
    const float trail_top = params_.trail_stiffness * (1.0f + params_.skew * 0.65f);
    const float trail_bot = params_.trail_stiffness * (1.0f - params_.skew * 0.55f);

    tl_.x = ExpLerp(tl_.x, target_left_, right_dir ? trail_top : lead_top, dt);
    tl_.y = ExpLerp(tl_.y, target_top_, lead_top * 0.92f, dt);

    tr_.x = ExpLerp(tr_.x, t_tr_x, right_dir ? lead_top : trail_top, dt);
    tr_.y = ExpLerp(tr_.y, target_top_, lead_top * 0.95f, dt);

    bl_.x = ExpLerp(bl_.x, target_left_, right_dir ? trail_bot : lead_bot, dt);
    bl_.y = ExpLerp(bl_.y, target_bottom_, lead_bot * 0.82f, dt);

    br_.x = ExpLerp(br_.x, t_tr_x, right_dir ? lead_bot : trail_bot, dt);
    br_.y = ExpLerp(br_.y, target_bottom_, lead_bot * 0.85f, dt);

    const float min_x = std::min({tl_.x, tr_.x, bl_.x, br_.x});
    const float max_x = std::max({tl_.x, tr_.x, bl_.x, br_.x});
    const float min_y = std::min({tl_.y, tr_.y, bl_.y, br_.y});
    const float max_y = std::max({tl_.y, tr_.y, bl_.y, br_.y});

    const float base_h = target_bottom_ - target_top_;
    stretch_ = std::max(0.0f, (max_x - min_x) - params_.caret_width)
             + std::max(0.0f, (max_y - min_y) - base_h);

    if (stretch_ < 1.2f) {
        idle_time_ += dt;
    } else {
        idle_time_ = 0.0f;
    }

    if (always_visible_) {
        motion_alpha_ = 1.0f;
        breathe_ = (idle_time_ > 0.35f)
            ? (0.56f + 0.44f * std::cos((idle_time_ - 0.35f) * 4.0f))
            : 1.0f;
    } else {
        // Auto-hide once settled so the host app's native caret is the ONLY cursor at rest
        breathe_ = 1.0f;
        if (idle_time_ <= 0.03f) {
            motion_alpha_ = 1.0f;
        } else {
            motion_alpha_ = std::max(0.0f, 1.0f - (idle_time_ - 0.03f) / 0.14f);
        }
    }
}

ColorRGBA SmearCursor::SampleBluePurpleFlow(float t, bool dark_scene, float alpha, bool prism_mode) {
    static constexpr std::array<std::array<float, 3>, 5> kDarkSoft = {{
        { 96.0f / 255.0f, 165.0f / 255.0f, 250.0f / 255.0f }, // sky blue
        {129.0f / 255.0f, 140.0f / 255.0f, 248.0f / 255.0f }, // periwinkle indigo
        {167.0f / 255.0f, 139.0f / 255.0f, 250.0f / 255.0f }, // lavender
        {192.0f / 255.0f, 132.0f / 255.0f, 252.0f / 255.0f }, // soft violet
        {103.0f / 255.0f, 232.0f / 255.0f, 249.0f / 255.0f }  // soft cyan-blue
    }};
    static constexpr std::array<std::array<float, 3>, 5> kLightSoft = {{
        { 37.0f / 255.0f,  99.0f / 255.0f, 235.0f / 255.0f },
        { 79.0f / 255.0f,  70.0f / 255.0f, 229.0f / 255.0f },
        {124.0f / 255.0f,  58.0f / 255.0f, 237.0f / 255.0f },
        {147.0f / 255.0f,  51.0f / 255.0f, 234.0f / 255.0f },
        { 14.0f / 255.0f, 165.0f / 255.0f, 233.0f / 255.0f }
    }};
    static constexpr std::array<std::array<float, 3>, 6> kDarkPrism = {{
        { 56.0f / 255.0f, 189.0f / 255.0f, 248.0f / 255.0f }, // cyan-sky
        { 96.0f / 255.0f, 165.0f / 255.0f, 250.0f / 255.0f }, // blue
        {129.0f / 255.0f, 140.0f / 255.0f, 248.0f / 255.0f }, // indigo
        {192.0f / 255.0f, 132.0f / 255.0f, 252.0f / 255.0f }, // violet
        {244.0f / 255.0f, 114.0f / 255.0f, 182.0f / 255.0f }, // soft rose
        {103.0f / 255.0f, 232.0f / 255.0f, 249.0f / 255.0f }  // ice cyan
    }};
    static constexpr std::array<std::array<float, 3>, 6> kLightPrism = {{
        {  2.0f / 255.0f, 132.0f / 255.0f, 199.0f / 255.0f },
        { 59.0f / 255.0f, 130.0f / 255.0f, 246.0f / 255.0f },
        { 99.0f / 255.0f, 102.0f / 255.0f, 241.0f / 255.0f },
        {147.0f / 255.0f,  51.0f / 255.0f, 234.0f / 255.0f },
        {219.0f / 255.0f,  39.0f / 255.0f, 119.0f / 255.0f },
        { 14.0f / 255.0f, 165.0f / 255.0f, 233.0f / 255.0f }
    }};

    const std::array<float, 3>* stops_ptr = nullptr;
    size_t stop_count = 0;
    if (prism_mode) {
        stops_ptr = dark_scene ? kDarkPrism.data() : kLightPrism.data();
        stop_count = kDarkPrism.size();
    } else {
        stops_ptr = dark_scene ? kDarkSoft.data() : kLightSoft.data();
        stop_count = kDarkSoft.size();
    }

    float u = std::fmod(t, 1.0f);
    if (u < 0.0f) u += 1.0f;

    const float pos = u * static_cast<float>(stop_count);
    const size_t i0 = static_cast<size_t>(pos) % stop_count;
    const size_t i1 = (i0 + 1) % stop_count;
    const float f = pos - std::floor(pos);
    const float s = f * f * (3.0f - 2.0f * f); // smoothstep

    return {
        stops_ptr[i0][0] + (stops_ptr[i1][0] - stops_ptr[i0][0]) * s,
        stops_ptr[i0][1] + (stops_ptr[i1][1] - stops_ptr[i0][1]) * s,
        stops_ptr[i0][2] + (stops_ptr[i1][2] - stops_ptr[i0][2]) * s,
        alpha
    };
}

} // namespace liuguang::ui
