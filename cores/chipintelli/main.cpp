#include "Arduino.h"
#include "ArduinoEvent.h"
#include "chipintelli_cwsl_bridge.h"

#if defined(CI_CHIP_CI1302) && defined(CI_VOICE_LEARNING) && !defined(__EXCEPTIONS)
#include <stdlib.h>
// The CI1302 learning layout leaves 0x39000 bytes for both cores. Pulling
// libstdc++'s verbose terminate handler through Stream's abstract vtable
// also links the demangler and unwinder. Keep the fatal abort behavior.
extern "C" __attribute__((weak, noreturn)) void __cxa_pure_virtual() {
    abort();
}
#endif

extern "C" {
#include "FreeRTOS.h"
#include "task.h"
#include "system_msg_deal.h"
#include "command_info.h"

// Implemented by the vendor wake-state module and also used by its CWSL app,
// but omitted from the SDK's public system_msg_deal.h declarations.
void set_state_enter_wakeup(uint32_t exit_wakeup_ms);
}

extern "C" void chipintelli_wifi_poll_hook(void) __attribute__((weak));

static TaskHandle_t s_arduinoTask;
static volatile chipintelli_sdk_state_t s_sdkState = CHIPINTELLI_SDK_NOT_STARTED;
static volatile chipintelli_loop_mode_t s_loopMode =
    CHIPINTELLI_LOOP_EVENT_DRIVEN;
static volatile chipintelli_arduino_fault_t s_arduinoFault =
    CHIPINTELLI_ARDUINO_FAULT_NONE;
static chipintelli_asr_callback_t s_asrCallback;
static void *s_asrCallbackArg;
static chipintelli_asr_event_callback_t s_asrEventCallback;
static void *s_asrEventCallbackArg;
static chipintelli_cwsl_callback_t s_cwslCallback;
static void *s_cwslCallbackArg;
static cmd_handle_t s_pendingAsrHandle;
static uint16_t s_pendingAsrFrames;
static int16_t s_pendingAsrScore;
static bool s_pendingAsrValid;

#ifndef ARDUINO_TASK_PRIORITY
#define ARDUINO_TASK_PRIORITY 2U
#endif
#ifndef ARDUINO_INTERACTIVE_TASK_PRIORITY
#define ARDUINO_INTERACTIVE_TASK_PRIORITY 3U
#endif
#ifndef ARDUINO_LOOP_EXECUTION_BUDGET_US
#define ARDUINO_LOOP_EXECUTION_BUDGET_US 2000U
#endif
#ifndef ARDUINO_LOOP_MAX_ITERATIONS
#define ARDUINO_LOOP_MAX_ITERATIONS 32U
#endif
#ifndef ARDUINO_EVENT_BUDGET
#define ARDUINO_EVENT_BUDGET 8U
#endif
#ifndef ARDUINO_FORCED_IDLE_WINDOWS
#define ARDUINO_FORCED_IDLE_WINDOWS 8U
#endif
#ifndef ARDUINO_LOW_POWER_POLL_MS
#define ARDUINO_LOW_POWER_POLL_MS 20U
#endif

static void initializeDefaultPins() {
    // Arduino owns only pins exposed by the selected variant. Leave flash,
    // reset and unbonded pads untouched; make every usable pin a high-impedance
    // GPIO until the sketch explicitly selects another function.
    for (uint8_t pin = 0; pin < NUM_DIGITAL_PINS; ++pin) {
#if defined(AUDIO_IN_FROM_DMIC) && AUDIO_IN_FROM_DMIC
        // The vendor SDK configures the PDM DATA/CLK pads before the Arduino
        // task starts. Preserve that mux instead of resetting it to GPIO.
        if (pin == PIN_PDM_DATA || pin == PIN_PDM_CLK) continue;
#endif
        if (g_APinDescription[pin].capabilities & PIN_CAP_GPIO) {
            pinMode(pin, INPUT);
            detachInterrupt(pin);
        }
    }
}

static void arduinoTask(void *) {
    initializeDefaultPins();
    setup();
    uint8_t windowsUntilForcedIdle = ARDUINO_FORCED_IDLE_WINDOWS;
    for (;;) {
        const chipintelli_loop_mode_t mode = s_loopMode;
        const uint32_t budgetStarted = micros();
        uint32_t iterations = 0U;
        do {
            chipintelli_arduino_dispatch_events(ARDUINO_EVENT_BUDGET,
                                                ARDUINO_LOOP_EXECUTION_BUDGET_US);
            if (chipintelli_wifi_poll_hook) chipintelli_wifi_poll_hook();
            loop();
            serialEventRun();
            if (chipintelli_watchdog_liveness_mask() != 0U) {
                chipintelli_watchdog_heartbeat(
                    CHIPINTELLI_LIVENESS_ARDUINO_LOOP);
            }
            ++iterations;
        } while (mode == CHIPINTELLI_LOOP_EVENT_DRIVEN &&
                 iterations < ARDUINO_LOOP_MAX_ITERATIONS &&
                 static_cast<uint32_t>(micros() - budgetStarted) <
                     ARDUINO_LOOP_EXECUTION_BUDGET_US);

        if (mode == CHIPINTELLI_LOOP_COMPATIBLE) {
            vTaskDelay(1);
            continue;
        }

        if (mode == CHIPINTELLI_LOOP_LOW_POWER) {
            TickType_t wait = pdMS_TO_TICKS(ARDUINO_LOW_POWER_POLL_MS);
            ulTaskNotifyTake(pdTRUE, wait > 0U ? wait : 1U);
            continue;
        }

        // Notifications end most windows early, while a forced one-tick sleep
        // periodically guarantees idle housekeeping even during an event flood.
        if (windowsUntilForcedIdle > 1U) {
            --windowsUntilForcedIdle;
            ulTaskNotifyTake(pdTRUE, 1U);
        } else {
            windowsUntilForcedIdle = ARDUINO_FORCED_IDLE_WINDOWS;
            vTaskDelay(1U);
        }
    }
}

extern "C" bool chipintelli_arduino_set_loop_mode(
    chipintelli_loop_mode_t mode) {
    if (mode > CHIPINTELLI_LOOP_LOW_POWER) return false;
    taskENTER_CRITICAL();
    s_loopMode = mode;
    taskEXIT_CRITICAL();
    chipintelli_arduino_wake();
    return true;
}

extern "C" chipintelli_loop_mode_t chipintelli_arduino_loop_mode(void) {
    return s_loopMode;
}

extern "C" bool chipintelli_arduino_set_interactive(bool enabled) {
    TaskHandle_t task = s_arduinoTask;
    if (task == nullptr || xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        return false;
    }
    vTaskPrioritySet(task, enabled ? ARDUINO_INTERACTIVE_TASK_PRIORITY
                                   : ARDUINO_TASK_PRIORITY);
    return true;
}

extern "C" chipintelli_arduino_fault_t chipintelli_arduino_fault(void) {
    return s_arduinoFault;
}

extern "C" int ci_arduino_sdk_start(void);
extern "C" bool chipintelli_sdk_begin(void) {
    taskENTER_CRITICAL();
    const chipintelli_sdk_state_t state = s_sdkState;
    if (state == CHIPINTELLI_SDK_STARTING || state == CHIPINTELLI_SDK_READY) {
        taskEXIT_CRITICAL();
        return true;
    }
    if (state == CHIPINTELLI_SDK_FAILED) {
        taskEXIT_CRITICAL();
        return false;
    }
    s_sdkState = CHIPINTELLI_SDK_STARTING;
    taskEXIT_CRITICAL();

    if (ci_arduino_sdk_start() == 0) {
        taskENTER_CRITICAL();
        s_sdkState = CHIPINTELLI_SDK_FAILED;
        taskEXIT_CRITICAL();
        return false;
    }
    return true;
}

extern "C" chipintelli_sdk_state_t chipintelli_sdk_state(void) {
    taskENTER_CRITICAL();
    const chipintelli_sdk_state_t state = s_sdkState;
    taskEXIT_CRITICAL();
    return state;
}

static void publishAsrEvent(chipintelli_asr_event_type_t eventType) {
    taskENTER_CRITICAL();
    chipintelli_asr_event_callback_t callback = s_asrEventCallback;
    void *callbackArg = s_asrEventCallbackArg;
    taskEXIT_CRITICAL();
    if (callback) {
        callback(eventType, callbackArg);
    }
}

// Called only by the Arduino-adapted vendor initialization task.
extern "C" void chipintelli_sdk_notify_ready(void) {
    bool becameReady = false;
    taskENTER_CRITICAL();
    if (s_sdkState == CHIPINTELLI_SDK_STARTING) {
        s_sdkState = CHIPINTELLI_SDK_READY;
        becameReady = true;
    }
    taskEXIT_CRITICAL();
    if (becameReady) {
        publishAsrEvent(CHIPINTELLI_ASR_EVENT_STARTED);
    }
}

extern "C" void chipintelli_sdk_notify_failed(void) {
    taskENTER_CRITICAL();
    s_sdkState = CHIPINTELLI_SDK_FAILED;
    taskEXIT_CRITICAL();
}

extern "C" void __real_vTaskStartScheduler(void);
extern "C" void __wrap_vTaskStartScheduler(void) {
    if (!s_arduinoTask) {
        BaseType_t result = xTaskCreate(arduinoTask, "arduino", 2048, nullptr,
                                        ARDUINO_TASK_PRIORITY, &s_arduinoTask);
        if (result != pdPASS) {
            // Keep a debugger-visible fault instead of silently spinning before
            // the scheduler can run the SDK's real-time and diagnostic tasks.
            s_arduinoFault = CHIPINTELLI_ARDUINO_FAULT_NO_MEMORY;
        } else {
            chipintelli_arduino_event_set_task(s_arduinoTask);
        }
    }
    __real_vTaskStartScheduler();
}

extern "C" void chipintelli_asr_set_callback(chipintelli_asr_callback_t callback, void *arg) {
    taskENTER_CRITICAL();
    s_asrCallback = callback;
    s_asrCallbackArg = arg;
    taskEXIT_CRITICAL();
}

extern "C" void chipintelli_asr_set_event_callback(
    chipintelli_asr_event_callback_t callback, void *arg) {
    taskENTER_CRITICAL();
    s_asrEventCallback = callback;
    s_asrEventCallbackArg = arg;
    const bool alreadyReady = callback && s_sdkState == CHIPINTELLI_SDK_READY;
    taskEXIT_CRITICAL();
    if (alreadyReady) {
        callback(CHIPINTELLI_ASR_EVENT_STARTED, arg);
    }
}

// These notifications run in vendor SDK tasks. ChipIntelliASR copies them to
// its zero-wait FreeRTOS queue; user handlers are dispatched later by tick().
extern "C" void sys_weakup_hook(void) {
    publishAsrEvent(CHIPINTELLI_ASR_EVENT_WAKEUP);
}

extern "C" void chipintelli_sdk_notify_asr_timeout(void) {
    publishAsrEvent(CHIPINTELLI_ASR_EVENT_TIMEOUT);
}

extern "C" bool chipintelli_asr_is_awake(void) {
#if defined(NO_ASR_FLOW) && NO_ASR_FLOW
    return false;
#else
    return chipintelli_sdk_state() == CHIPINTELLI_SDK_READY &&
           get_wakeup_state() == SYS_STATE_WAKEUP;
#endif
}

extern "C" bool chipintelli_asr_keep_awake_for(uint32_t timeoutMs) {
#if defined(NO_ASR_FLOW) && NO_ASR_FLOW
    (void)timeoutMs;
    return false;
#else
    // Only replace the active wake timer. Refuse to wake the recognizer from
    // an old queued result after the SDK has already returned to wake-only
    // listening mode.
    if (timeoutMs == 0U || !chipintelli_asr_is_awake()) {
        return false;
    }
    set_state_enter_wakeup(timeoutMs);
    return true;
#endif
}

extern "C" bool chipintelli_asr_set_wake_word_enabled(bool enabled) {
#if defined(NO_ASR_FLOW) && NO_ASR_FLOW
    (void)enabled;
    return false;
#else
    if (chipintelli_sdk_state() != CHIPINTELLI_SDK_READY) {
        return false;
    }

    sys_msg_t message = {};
    message.msg_type = SYS_MSG_TYPE_CMD_INFO;
    message.msg_data.cmd_info_data.cmd_info_status =
        enabled ? MSG_CMD_INFO_STATUS_ARDUINO_ENABLE_WAKE_WORD
                : MSG_CMD_INFO_STATUS_ARDUINO_DISABLE_WAKE_WORD;
    return send_msg_to_sys_task(&message, nullptr) == pdPASS;
#endif
}

static bool isValidCwslWordType(chipintelli_cwsl_word_type_t wordType,
                                bool allowAll) {
    return wordType == CHIPINTELLI_CWSL_COMMAND_WORD ||
           wordType == CHIPINTELLI_CWSL_WAKE_WORD ||
           (allowAll && wordType == CHIPINTELLI_CWSL_ALL_WORDS);
}

extern "C" bool chipintelli_cwsl_profile_enabled(void) {
#if USE_CWSL
    return true;
#else
    return false;
#endif
}

extern "C" void chipintelli_cwsl_set_callback(chipintelli_cwsl_callback_t callback,
                                                void *arg) {
    taskENTER_CRITICAL();
    s_cwslCallback = callback;
    s_cwslCallbackArg = arg;
    taskEXIT_CRITICAL();
}

extern "C" void chipintelli_cwsl_notify_event(uint8_t eventType,
                                                uint32_t commandId,
                                                uint16_t groupId,
                                                uint8_t wordType,
                                                uint8_t attempt,
                                                uint8_t result,
                                                uint32_t distance) {
    static_assert(static_cast<int>(CHIPINTELLI_CWSL_LEARNING_STARTED) ==
                      static_cast<int>(CI_ARDUINO_CWSL_EVENT_LEARNING_STARTED),
                  "CWSL event ABI mismatch");
    static_assert(static_cast<int>(CHIPINTELLI_CWSL_RECOGNIZED) ==
                      static_cast<int>(CI_ARDUINO_CWSL_EVENT_RECOGNIZED),
                  "CWSL event ABI mismatch");
    static_assert(static_cast<int>(CHIPINTELLI_CWSL_DELETE_FAILED) ==
                      static_cast<int>(CI_ARDUINO_CWSL_EVENT_DELETE_FAILED),
                  "CWSL event ABI mismatch");

    taskENTER_CRITICAL();
    chipintelli_cwsl_callback_t callback = s_cwslCallback;
    void *callbackArg = s_cwslCallbackArg;
    taskEXIT_CRITICAL();
    if (callback) {
        const chipintelli_cwsl_event_t event = {
            eventType,
            wordType,
            attempt,
            result,
            commandId,
            groupId,
            distance
        };
        callback(&event, callbackArg);
    }
}

extern "C" bool chipintelli_cwsl_learn(uint32_t commandId,
                                         uint16_t groupId,
                                         chipintelli_cwsl_word_type_t wordType) {
#if USE_CWSL
    if (chipintelli_sdk_state() != CHIPINTELLI_SDK_READY ||
        !isValidCwslWordType(wordType, false) ||
        commandId > UINT16_MAX || groupId > UINT8_MAX) {
        return false;
    }
    return ci_arduino_cwsl_learn_word(commandId, groupId, wordType) == 0;
#else
    (void)commandId;
    (void)groupId;
    (void)wordType;
    return false;
#endif
}

extern "C" bool chipintelli_cwsl_cancel(void) {
#if USE_CWSL
    return chipintelli_sdk_state() == CHIPINTELLI_SDK_READY &&
           ci_arduino_cwsl_cancel_learning() == 0;
#else
    return false;
#endif
}

extern "C" bool chipintelli_cwsl_erase(uint32_t commandId,
                                         uint16_t groupId,
                                         chipintelli_cwsl_word_type_t wordType) {
#if USE_CWSL
    if (chipintelli_sdk_state() != CHIPINTELLI_SDK_READY ||
        !isValidCwslWordType(wordType, true) ||
        (commandId != UINT32_MAX && commandId > UINT16_MAX) ||
        (groupId != UINT16_MAX && groupId > UINT8_MAX)) {
        return false;
    }
    return ci_arduino_cwsl_delete_word(commandId, groupId, wordType) == 0;
#else
    (void)commandId;
    (void)groupId;
    (void)wordType;
    return false;
#endif
}

extern "C" chipintelli_cwsl_state_t chipintelli_cwsl_state(void) {
#if USE_CWSL
    if (chipintelli_sdk_state() != CHIPINTELLI_SDK_READY) {
        return CHIPINTELLI_CWSL_UNAVAILABLE;
    }
    return static_cast<chipintelli_cwsl_state_t>(ci_arduino_cwsl_get_status());
#else
    return CHIPINTELLI_CWSL_UNAVAILABLE;
#endif
}

extern "C" int chipintelli_cwsl_template_count(
    chipintelli_cwsl_word_type_t wordType) {
#if USE_CWSL
    if (chipintelli_sdk_state() != CHIPINTELLI_SDK_READY ||
        !isValidCwslWordType(wordType, true)) {
        return -1;
    }
    return ci_arduino_cwsl_get_template_count(wordType);
#else
    (void)wordType;
    return -1;
#endif
}

extern "C" int chipintelli_cwsl_remaining_templates(void) {
#if USE_CWSL
    return chipintelli_sdk_state() == CHIPINTELLI_SDK_READY
               ? ci_arduino_cwsl_get_remaining_templates()
               : -1;
#else
    return -1;
#endif
}

extern "C" int chipintelli_cwsl_max_templates(void) {
#if USE_CWSL
    return chipintelli_sdk_state() == CHIPINTELLI_SDK_READY
               ? ci_arduino_cwsl_get_max_templates()
               : -1;
#else
    return -1;
#endif
}

extern "C" uint32_t __real_deal_asr_msg_by_cmd_id(sys_msg_asr_data_t *, cmd_handle_t, uint16_t);
extern "C" uint32_t __wrap_deal_asr_msg_by_cmd_id(sys_msg_asr_data_t *message,
                                                    cmd_handle_t handle,
                                                    uint16_t commandId) {
    const uint32_t handled = __real_deal_asr_msg_by_cmd_id(message, handle, commandId);
    if (message &&
        (message->asr_status == MSG_ASR_STATUS_GOOD_RESULT ||
         message->asr_status == MSG_CWSL_STATUS_GOOD_RESULT)) {
        s_pendingAsrHandle = handle;
        s_pendingAsrFrames = message->asr_frames;
        s_pendingAsrScore = message->asr_score;
        s_pendingAsrValid = true;
    }
    return handled;
}

extern "C" void __real_sys_asr_result_hook(cmd_handle_t, uint8_t);
extern "C" void __wrap_sys_asr_result_hook(cmd_handle_t handle, uint8_t score) {
    // Preserve the SDK hook first: it forwards the result over the configured
    // UART/I2C protocol before Arduino user code is notified.
    __real_sys_asr_result_hook(handle, score);

    taskENTER_CRITICAL();
    chipintelli_asr_callback_t callback = s_asrCallback;
    void *callbackArg = s_asrCallbackArg;
    taskEXIT_CRITICAL();
    if (callback) {
        uint16_t frames = 0;
        int16_t resultScore = static_cast<int16_t>(score);
        if (s_pendingAsrValid && s_pendingAsrHandle == handle &&
            static_cast<uint8_t>(s_pendingAsrScore) == score) {
            frames = s_pendingAsrFrames;
            resultScore = s_pendingAsrScore;
        }
        chipintelli_asr_result_t result = {
            cmd_info_get_command_id(handle),
            cmd_info_get_semantic_id(handle),
            resultScore,
            frames,
            cmd_info_is_wakeup_word(handle) != 0U,
            cmd_info_get_command_string(handle)
        };
        callback(&result, callbackArg);
    }
    s_pendingAsrValid = false;
}
