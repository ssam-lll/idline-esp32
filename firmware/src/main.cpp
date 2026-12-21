#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include "config.h"
#include "types.h"
#include "ipc.h"
#include "mux.h"
#include "sensor.h"
#include "motor.h"
#include "pid.h"
#include "pantalla.h"
#include "telemetria.h"

using namespace idline;

// Single-writer/single-reader IPC buses between Core 0 (supervisor) and Core 1 (control).
static Seqlock<SupervisorCommand> g_supervisor_bus;
static Seqlock<ControlTelemetry>  g_telemetry_bus;

// Shared run-sample buffer: written by Core 1 (control), read by Core 0 (Serial dump & Telemetria).
// Access to g_sample_count, g_recorded_profile, and g_run_buffer entries MUST hold g_run_buf_mux.
constexpr size_t kMaxSamples = 4000;
static portMUX_TYPE g_run_buf_mux = portMUX_INITIALIZER_UNLOCKED;
static RunSample    g_run_buffer[kMaxSamples];
static size_t       g_sample_count = 0;
static uint8_t      g_recorded_profile = 0;

// Written once in setup() before tasks are created (safe to read concurrently afterward).
static bool    g_wifi_enabled = true;
static uint8_t g_boot_profile = 0;

static PantallaTFT g_pantalla;
static Telemetria  g_telemetria;

static const char* reset_reason_to_str(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_POWERON:   return "POWERON";
        case ESP_RST_EXT:       return "EXT";
        case ESP_RST_SW:        return "SW";
        case ESP_RST_PANIC:     return "PANIC";
        case ESP_RST_INT_WDT:   return "INT_WDT";
        case ESP_RST_TASK_WDT:  return "TASK_WDT";
        case ESP_RST_WDT:       return "WDT";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
        case ESP_RST_BROWNOUT:  return "BROWNOUT";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "UNKNOWN";
    }
}

void control_task_core1(void* pvParameters) {
    Multiplexor    mux;
    BarraSensores  barra(mux, SensorBarMode::kCenter8_C4_C11);
    Motor          motor;
    ControladorPID pid(default_pid_tuning());

    mux.begin();
    barra.begin();
    motor.begin();

    TickType_t last_wake = xTaskGetTickCount();
    uint32_t tick = 0;
    bool recording = false;

    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1));
        const uint32_t t0_us = micros();

        const SupervisorCommand cmd = g_supervisor_bus.read();
        const RawSensorFrame    raw = mux.escanearFrame(tick, barra.modo());
        const ControlTelemetry  tel = barra.procesarPaso(raw, cmd, pid, motor, t0_us, tick);

        if (tel.current_mode == RobotMode::kRunning) {
            if (tick % 20 == 0) {
                RunSample s{};
                bool push_live = false;

                portENTER_CRITICAL(&g_run_buf_mux);
                if (!recording) {
                    recording = true;
                    g_sample_count = 0;
                    g_recorded_profile = cmd.profile_idx;
                }
                s = RunSample{
                    static_cast<uint16_t>(g_sample_count * 20),
                    tel.position,
                    tel.m1_pwm,
                    tel.m2_pwm,
                    static_cast<uint8_t>(tel.line_status)
                };
                if (g_sample_count < kMaxSamples) {
                    g_run_buffer[g_sample_count++] = s;
                }
                push_live = true;
                portEXIT_CRITICAL(&g_run_buf_mux);

                if (push_live) {
                    g_telemetria.pushSample(s);
                }
            }
        } else {
            recording = false;
        }

        g_telemetry_bus.publish(tel.with_loop_time(micros() - t0_us));
        ++tick;
    }
}

void supervisor_task_core0(void* pvParameters) {
    g_pantalla.begin();
    vTaskDelay(pdMS_TO_TICKS(100));
    g_telemetria.setRunBuffer(g_run_buffer, &g_sample_count);
    g_telemetria.begin(g_wifi_enabled);

    SupervisorState sup_state{};
    sup_state.command.target_mode = RobotMode::kIdle;
    sup_state.active_profile = g_boot_profile;
    sup_state.command.profile_idx = g_boot_profile;
    sup_state.command.base_speed = kProfiles[g_boot_profile].speed;
    sup_state.command.pid_kp = kProfiles[g_boot_profile].kp;
    sup_state.command.pid_kd = kProfiles[g_boot_profile].kd;
    sup_state.command.pid_ki = 0.0f;
    sup_state.wifi_enabled = g_wifi_enabled;
    sup_state.track_id = 1;
    sup_state.upload_memory_seq = 0;

    TickType_t last_wake = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(20));
        const uint32_t now_ms = millis();

        if (Serial.available()) {
            String line = Serial.readStringUntil('\n');
            line.trim();
            if (line == "dump" || line == "runs") {
                portENTER_CRITICAL(&g_run_buf_mux);
                const uint8_t pidx = g_recorded_profile % kNumProfiles;
                const size_t total = g_sample_count;
                portEXIT_CRITICAL(&g_run_buf_mux);

                Serial.printf("#run,1,profile,%s,speed,%d,kp,%.2f,kd,%.2f,samples,%u\n",
                              kProfiles[pidx].name,
                              kProfiles[pidx].speed,
                              kProfiles[pidx].kp,
                              kProfiles[pidx].kd,
                              (unsigned)total);
                Serial.println("t_ms,pos,m1,m2,status");
                for (size_t i = 0; i < total; ++i) {
                    RunSample s{};
                    bool valid = false;
                    portENTER_CRITICAL(&g_run_buf_mux);
                    if (i < g_sample_count) {
                        s = g_run_buffer[i];
                        valid = true;
                    }
                    portEXIT_CRITICAL(&g_run_buf_mux);
                    if (!valid) {
                        break;
                    }
                    Serial.printf("%u,%d,%d,%d,%u\n",
                                  s.t_ms, s.pos, s.m1, s.m2, s.status);
                }
                Serial.println("#end");
            } else if (line == "status") {
                portENTER_CRITICAL(&g_run_buf_mux);
                const size_t total = g_sample_count;
                portEXIT_CRITICAL(&g_run_buf_mux);

                Serial.printf("MODO:%d VBAT:%u SPEED:%d KP:%.2f KD:%.2f WIFI:%d HTTP:%d SAMPLES:%u TRACK:%u\n",
                              (int)sup_state.command.target_mode,
                              (unsigned)g_telemetry_bus.read().vbat_mv,
                              sup_state.command.base_speed,
                              sup_state.command.pid_kp,
                              sup_state.command.pid_kd,
                              sup_state.wifi_connected ? 1 : 0,
                              sup_state.http_connected ? 1 : 0,
                              (unsigned)total,
                              sup_state.track_id);
            }
        }

        const ControlTelemetry tel = g_telemetry_bus.read();
        g_telemetria.tick(now_ms, tel, &sup_state);
        g_pantalla.renderizarDiferencial(now_ms, sup_state, tel);

        g_supervisor_bus.publish(sup_state.command);
    }
}

void setup() {
    Serial.begin(115200);
    Serial.setTimeout(5);

    // Hardware brownout detector stays ENABLED to protect flash/NVS and expose real power sag.
    const esp_reset_reason_t reset_reason = esp_reset_reason();
    if (reset_reason == ESP_RST_BROWNOUT) {
        Serial.println("[BOOT][WARN] Reinicio por BROWNOUT detectado! Verifique bateria 2S, Mini-360 (~5.35V), AMS1117-3.3 y capacitor C3 (470uF).");
    }

    g_wifi_enabled = true;

    Preferences prefs;
    if (prefs.begin("idline", true)) {
        g_boot_profile = prefs.getUChar("prof", 0) % kNumProfiles;
        prefs.end();
    } else {
        g_boot_profile = 0;
    }

    Serial.printf("[BOOT] IDLine ESP32 | Reset=%s | WiFi=%s | Perfil=%s\n",
                  reset_reason_to_str(reset_reason),
                  g_wifi_enabled ? "ON" : "OFF",
                  kProfiles[g_boot_profile].name);

    const BaseType_t c1_ok = xTaskCreatePinnedToCore(control_task_core1, "ControlCore1", 8192, nullptr, 5, nullptr, 1);
    const BaseType_t c0_ok = xTaskCreatePinnedToCore(supervisor_task_core0, "SupervCore0", 8192, nullptr, 2, nullptr, 0);
    if (c1_ok != pdPASS || c0_ok != pdPASS) {
        Serial.printf("[BOOT][ERR] Fallo creacion de tareas FreeRTOS (core1=%ld, core0=%ld)\n",
                      (long)c1_ok, (long)c0_ok);
    }
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}
