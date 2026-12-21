#include <unity.h>
#include <cmath>
#include <limits>

#include "pid.h"

using idline::ControladorPID;
using idline::DriveCommand;
using idline::LineStatus;
using idline::PidTuning;
using idline::default_pid_tuning;

static PidTuning make_tuning(float kp, float ki, float kd,
                             float lpf_alpha = 1.0f,
                             int16_t base_speed = 500,
                             int16_t max_speed = 1023,
                             int16_t max_integral = 300) {
    PidTuning t{};
    t.kp = kp;
    t.ki = ki;
    t.kd = kd;
    t.lpf_alpha = lpf_alpha;
    t.base_speed = base_speed;
    t.max_speed = max_speed;
    t.max_integral = max_integral;
    return t;
}

void setUp(void) {}
void tearDown(void) {}

// --- 1. Configuration & Defaults ---

void test_default_tuning_and_setters(void) {
    ControladorPID pid;
    const PidTuning def = default_pid_tuning();
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, def.kp, pid.tuning().kp);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, def.ki, pid.tuning().ki);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, def.kd, pid.tuning().kd);
    TEST_ASSERT_EQUAL_INT16(def.base_speed, pid.tuning().base_speed);

    pid.setGains(0.8f, 0.1f, 4.0f, 650);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.8f, pid.tuning().kp);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.1f, pid.tuning().ki);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 4.0f, pid.tuning().kd);
    TEST_ASSERT_EQUAL_INT16(650, pid.tuning().base_speed);

    PidTuning custom = make_tuning(1.2f, 0.05f, 2.5f, 0.3f, 700, 900, 200);
    pid.actualizarParametros(custom);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 1.2f, pid.tuning().kp);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.3f, pid.tuning().lpf_alpha);
    TEST_ASSERT_EQUAL_INT16(900, pid.tuning().max_speed);
    TEST_ASSERT_EQUAL_INT16(200, pid.tuning().max_integral);
}

// --- 2. Proportional Response & Symmetry ---

void test_proportional_zero_error(void) {
    ControladorPID pid(make_tuning(0.5f, 0.0f, 0.0f, 1.0f, 500));
    int16_t out_pid = 999;
    DriveCommand cmd = pid.calcular(0, LineStatus::kOnLine, 0.001f, &out_pid);

    TEST_ASSERT_EQUAL_INT(static_cast<int>(DriveCommand::Type::kDifferential),
                          static_cast<int>(cmd.type));
    TEST_ASSERT_EQUAL_INT16(0, out_pid);
    TEST_ASSERT_EQUAL_INT16(500, cmd.left_pwm);
    TEST_ASSERT_EQUAL_INT16(500, cmd.right_pwm);
}

void test_proportional_positive_and_negative_symmetry(void) {
    ControladorPID pid_pos(make_tuning(0.5f, 0.0f, 0.0f, 1.0f, 500, 1023));
    ControladorPID pid_neg(make_tuning(0.5f, 0.0f, 0.0f, 1.0f, 500, 1023));

    int16_t out_pos = 0;
    int16_t out_neg = 0;
    DriveCommand cmd_pos = pid_pos.calcular(200, LineStatus::kOnLine, 0.001f, &out_pos);
    DriveCommand cmd_neg = pid_neg.calcular(-200, LineStatus::kOnLine, 0.001f, &out_neg);

    TEST_ASSERT_EQUAL_INT16(100, out_pos);
    TEST_ASSERT_EQUAL_INT16(-100, out_neg);
    TEST_ASSERT_EQUAL_INT16(out_pos, -out_neg);
    TEST_ASSERT_EQUAL_INT16(cmd_pos.left_pwm, cmd_neg.right_pwm);
    TEST_ASSERT_EQUAL_INT16(cmd_pos.right_pwm, cmd_neg.left_pwm);
}

// --- 3. Integral Accumulation & Anti-Windup ---

void test_integral_accumulation_and_clamping(void) {
    // ki=100, error=100, dt=0.01s -> +100 per step, clamped at max_integral=250
    ControladorPID pid(make_tuning(0.0f, 100.0f, 0.0f, 1.0f, 500, 1023, 250));
    int16_t out_pid = 0;

    pid.calcular(100, LineStatus::kOnLine, 0.01f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(100, out_pid);

    pid.calcular(100, LineStatus::kOnLine, 0.01f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(200, out_pid);

    pid.calcular(100, LineStatus::kOnLine, 0.01f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(250, out_pid);

    pid.calcular(100, LineStatus::kOnLine, 0.01f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(250, out_pid);

    // Negative clamping symmetry
    pid.reset();
    for (int i = 0; i < 4; ++i) {
        pid.calcular(-100, LineStatus::kOnLine, 0.01f, &out_pid);
    }
    TEST_ASSERT_EQUAL_INT16(-250, out_pid);
}

void test_integral_anti_windup_stops_when_saturated(void) {
    // Large kp drives pre_sum >= max_speed (500 * 2.0 = 1000 >= 500)
    ControladorPID pid(make_tuning(2.0f, 50.0f, 0.0f, 1.0f, 400, 500, 300));
    int16_t out_pid = 0;

    for (int i = 0; i < 10; ++i) {
        pid.calcular(500, LineStatus::kOnLine, 0.01f, &out_pid);
    }
    // If anti-windup works, integral stayed 0 and output is purely p_term = 1000
    TEST_ASSERT_EQUAL_INT16(1000, out_pid);

    // Returning to error=0 must immediately return out_pid=0 (no stored windup)
    pid.calcular(0, LineStatus::kOnLine, 0.01f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(0, out_pid);
}

// --- 4. Derivative Response, Filtering & dt Handling ---

void test_derivative_step_and_steady_state_zero(void) {
    // lpf_alpha = 1.0 => unfiltered derivative = (error - last_error) / dt_ms
    ControladorPID pid(make_tuning(0.0f, 0.0f, 2.0f, 1.0f, 500, 1023));
    int16_t out_pid = 0;

    // Step 0 -> 100 over dt=0.001s (1 ms): d = 100 / 1 = 100, d_term = 200
    pid.calcular(100, LineStatus::kOnLine, 0.001f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(200, out_pid);

    // Constant error => derivative becomes 0
    pid.calcular(100, LineStatus::kOnLine, 0.001f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(0, out_pid);

    // Step down 100 -> 0 over dt=0.002s (2 ms): d = -100 / 2 = -50, d_term = -100
    pid.calcular(0, LineStatus::kOnLine, 0.002f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(-100, out_pid);
}

void test_derivative_lpf_alpha_smoothing(void) {
    // lpf_alpha = 0.25, kd = 4.0
    ControladorPID pid(make_tuning(0.0f, 0.0f, 4.0f, 0.25f, 500, 1023));
    int16_t out_pid = 0;

    // Step 0 -> 100 over 1 ms: raw d=100, filtered=25, d_term=100
    pid.calcular(100, LineStatus::kOnLine, 0.001f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(100, out_pid);

    // Steady state: raw d=0, filtered=18.75, d_term=75
    pid.calcular(100, LineStatus::kOnLine, 0.001f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(75, out_pid);
}

void test_dt_protection_zero_negative_huge_tiny(void) {
    ControladorPID pid_zero(make_tuning(0.0f, 0.0f, 1.0f, 1.0f, 500));
    ControladorPID pid_neg(make_tuning(0.0f, 0.0f, 1.0f, 1.0f, 500));
    ControladorPID pid_huge(make_tuning(0.0f, 0.0f, 1.0f, 1.0f, 500));
    ControladorPID pid_ref(make_tuning(0.0f, 0.0f, 1.0f, 1.0f, 500));

    int16_t out_zero = 0, out_neg = 0, out_huge = 0, out_ref = 0;
    pid_zero.calcular(100, LineStatus::kOnLine, 0.0f, &out_zero);
    pid_neg.calcular(100, LineStatus::kOnLine, -0.01f, &out_neg);
    pid_huge.calcular(100, LineStatus::kOnLine, 1.0f, &out_huge);
    pid_ref.calcular(100, LineStatus::kOnLine, 0.001f, &out_ref);

    TEST_ASSERT_EQUAL_INT16(out_ref, out_zero);
    TEST_ASSERT_EQUAL_INT16(out_ref, out_neg);
    TEST_ASSERT_EQUAL_INT16(out_ref, out_huge);

    // +Inf falls back to 0.001f (dt > 0.05f)
    ControladorPID pid_inf(make_tuning(0.0f, 0.0f, 1.0f, 1.0f, 500));
    int16_t out_inf = 0;
    pid_inf.calcular(100, LineStatus::kOnLine, std::numeric_limits<float>::infinity(), &out_inf);
    TEST_ASSERT_EQUAL_INT16(out_ref, out_inf);

    // Very small dt (0.1 ms) clamps dt_ms to 0.5 ms => derivative = 100 / 0.5 = 200
    ControladorPID pid_tiny(make_tuning(0.0f, 0.0f, 1.0f, 1.0f, 500));
    int16_t out_tiny = 0;
    pid_tiny.calcular(100, LineStatus::kOnLine, 0.0001f, &out_tiny);
    TEST_ASSERT_EQUAL_INT16(200, out_tiny);
}

// --- 5. Output Clamping & Curve Speed Reduction ---

void test_output_clamping_limits(void) {
    ControladorPID pid(make_tuning(2.0f, 0.0f, 0.0f, 1.0f, 800, 1000));
    int16_t out_pid = 0;

    DriveCommand cmd_pos = pid.calcular(1000, LineStatus::kOnLine, 0.001f, &out_pid);
    TEST_ASSERT_TRUE(cmd_pos.left_pwm <= 1000 && cmd_pos.left_pwm >= -1000);
    TEST_ASSERT_TRUE(cmd_pos.right_pwm <= 1000 && cmd_pos.right_pwm >= -1000);
    TEST_ASSERT_EQUAL_INT16(1000, cmd_pos.left_pwm);
    TEST_ASSERT_EQUAL_INT16(-1000, cmd_pos.right_pwm);

    DriveCommand cmd_neg = pid.calcular(-1000, LineStatus::kOnLine, 0.001f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(-1000, cmd_neg.left_pwm);
    TEST_ASSERT_EQUAL_INT16(1000, cmd_neg.right_pwm);
}

void test_curve_speed_reduction(void) {
    // base_speed=900, kp=0 => both motors equal reduced current_speed
    ControladorPID pid(make_tuning(0.0f, 0.0f, 0.0f, 1.0f, 900, 1023));
    DriveCommand cmd_straight = pid.calcular(0, LineStatus::kOnLine, 0.001f);
    DriveCommand cmd_curve = pid.calcular(1000, LineStatus::kOnLine, 0.001f);

    TEST_ASSERT_EQUAL_INT16(900, cmd_straight.left_pwm);
    TEST_ASSERT_EQUAL_INT16(900, cmd_straight.right_pwm);
    // reduccion_curva = (1000 * 900) / 4500 = 200 => 700
    TEST_ASSERT_EQUAL_INT16(700, cmd_curve.left_pwm);
    TEST_ASSERT_EQUAL_INT16(700, cmd_curve.right_pwm);
}

// --- 6. Line Lost Recovery & Timeout Brake ---

void test_line_lost_left_right_and_timeout_brake(void) {
    ControladorPID pid(make_tuning(0.5f, 0.0f, 3.0f, 0.25f, 600, 1000));
    int16_t out_pid = 0;

    DriveCommand lost_l = pid.calcular(-1000, LineStatus::kLostLeft, 0.001f, &out_pid, 200);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(DriveCommand::Type::kDifferential),
                          static_cast<int>(lost_l.type));
    TEST_ASSERT_EQUAL_INT16(-1000, out_pid);
    TEST_ASSERT_TRUE(lost_l.left_pwm < 0);
    TEST_ASSERT_TRUE(lost_l.right_pwm > 0);

    DriveCommand lost_r = pid.calcular(1000, LineStatus::kLostRight, 0.001f, &out_pid, 200);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(DriveCommand::Type::kDifferential),
                          static_cast<int>(lost_r.type));
    TEST_ASSERT_EQUAL_INT16(1000, out_pid);
    TEST_ASSERT_TRUE(lost_r.left_pwm > 0);
    TEST_ASSERT_TRUE(lost_r.right_pwm < 0);

    DriveCommand brk = pid.calcular(-1000, LineStatus::kLostLeft, 0.001f, &out_pid, 1200);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(DriveCommand::Type::kShortBrake),
                          static_cast<int>(brk.type));
    TEST_ASSERT_EQUAL_INT16(0, out_pid);
}

// --- 7. Reset & Edge Cases ---

void test_reset_clears_integral_and_derivative_state(void) {
    ControladorPID pid(make_tuning(0.2f, 50.0f, 2.0f, 0.5f, 500, 1023, 300));
    ControladorPID fresh(make_tuning(0.2f, 50.0f, 2.0f, 0.5f, 500, 1023, 300));

    int16_t out_pid = 0;
    for (int i = 0; i < 5; ++i) {
        pid.calcular(300, LineStatus::kOnLine, 0.005f, &out_pid);
    }

    pid.reset();

    int16_t out_after_reset = 0;
    int16_t out_fresh = 0;
    DriveCommand cmd_reset = pid.calcular(150, LineStatus::kOnLine, 0.001f, &out_after_reset);
    DriveCommand cmd_fresh = fresh.calcular(150, LineStatus::kOnLine, 0.001f, &out_fresh);

    TEST_ASSERT_EQUAL_INT16(out_fresh, out_after_reset);
    TEST_ASSERT_EQUAL_INT16(cmd_fresh.left_pwm, cmd_reset.left_pwm);
    TEST_ASSERT_EQUAL_INT16(cmd_fresh.right_pwm, cmd_reset.right_pwm);
}

void test_zero_gains_and_small_error_edge_cases(void) {
    ControladorPID pid_zero(make_tuning(0.0f, 0.0f, 0.0f, 1.0f, 480, 1023));
    int16_t out_pid = 42;
    DriveCommand cmd = pid_zero.calcular(500, LineStatus::kOnLine, 0.001f, &out_pid);
    TEST_ASSERT_EQUAL_INT16(0, out_pid);
    TEST_ASSERT_EQUAL_INT16(cmd.left_pwm, cmd.right_pwm);

    // Passing out_pid = nullptr must be safe
    DriveCommand cmd_null = pid_zero.calcular(1, LineStatus::kOnLine, 0.001f, nullptr);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(DriveCommand::Type::kDifferential),
                          static_cast<int>(cmd_null.type));

    // Very small error (+1) with kp=0.45f: out_pid truncates to 0, while
    // left = int16_t(480 + 0.45) = 480 and right = int16_t(480 - 0.45) = 479.
    ControladorPID pid_small(make_tuning(0.45f, 0.0f, 0.0f, 1.0f, 480, 1023));
    int16_t out_small = 0;
    DriveCommand cmd_s = pid_small.calcular(1, LineStatus::kOnLine, 0.001f, &out_small);
    TEST_ASSERT_EQUAL_INT16(0, out_small);
    TEST_ASSERT_EQUAL_INT16(480, cmd_s.left_pwm);
    TEST_ASSERT_EQUAL_INT16(479, cmd_s.right_pwm);
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_default_tuning_and_setters);
    RUN_TEST(test_proportional_zero_error);
    RUN_TEST(test_proportional_positive_and_negative_symmetry);
    RUN_TEST(test_integral_accumulation_and_clamping);
    RUN_TEST(test_integral_anti_windup_stops_when_saturated);
    RUN_TEST(test_derivative_step_and_steady_state_zero);
    RUN_TEST(test_derivative_lpf_alpha_smoothing);
    RUN_TEST(test_dt_protection_zero_negative_huge_tiny);
    RUN_TEST(test_output_clamping_limits);
    RUN_TEST(test_curve_speed_reduction);
    RUN_TEST(test_line_lost_left_right_and_timeout_brake);
    RUN_TEST(test_reset_clears_integral_and_derivative_state);
    RUN_TEST(test_zero_gains_and_small_error_edge_cases);
    return UNITY_END();
}
