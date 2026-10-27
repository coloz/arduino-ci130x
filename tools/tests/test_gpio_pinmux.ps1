param(
    [string]$Cxx = '',
    [string]$BuildDirectory = ''
)

# Evaluate production GPIO code with recording SDK stubs at compile time. This
# needs only a C++17 compiler (the packaged Nuclei GCC works), not a host runner
# or a connected board. Target builds and physical waveform tests remain separate.
$ErrorActionPreference = 'Stop'
$platformRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
if (-not $BuildDirectory) {
    $BuildDirectory = Join-Path $platformRoot '.build/gpio-pinmux'
}
New-Item -ItemType Directory -Force -Path $BuildDirectory | Out-Null
$BuildDirectory = (Resolve-Path -LiteralPath $BuildDirectory).Path
if (-not $Cxx) {
    foreach ($candidate in @('g++', 'clang++', 'riscv-nuclei-elf-g++')) {
        $command = Get-Command $candidate -ErrorAction SilentlyContinue
        if ($command) { $Cxx = $command.Source; break }
    }
}
if (-not $Cxx) {
    $candidate = Join-Path $platformRoot 'package/dist-validation/toolchain/gcc_fix_raissrc/bin/riscv-nuclei-elf-g++.exe'
    if (Test-Path -LiteralPath $candidate) { $Cxx = $candidate }
}
if (-not $Cxx) { throw 'A C++17 compiler is required; pass its path with -Cxx.' }

function Read-Source([string]$relativePath) {
    return [IO.File]::ReadAllText((Join-Path $platformRoot $relativePath))
}

function Extract-Function([string]$source, [string]$declaration) {
    $match = [regex]::Match($source, '(?ms)^' + [regex]::Escape($declaration) + '\([^;]*?\)\s*\{.*?^\}')
    if (-not $match.Success) { throw ('Production function changed: ' + $declaration) }
    # Member constexpr functions let recording SDK stubs retain their state
    # while static_assert executes the production control flow. C++17 requires
    # initialization of trigger even though every production switch arm assigns
    # it before use; this initialization does not replace any branch behavior.
    $function = $match.Value.Replace('gpio_trigger_t trigger;', 'gpio_trigger_t trigger = {};')
    return [regex]::Replace($function, '^(?:static )?', 'constexpr ')
}

$digital = Read-Source 'cores/chipintelli/wiring_digital.cpp'
$arduino = Read-Source 'cores/chipintelli/Arduino.h'
$constants = [regex]::Matches($arduino, '(?m)^#define (?:HIGH|LOW|INPUT|OUTPUT|INPUT_PULLUP|INPUT_PULLDOWN|OUTPUT_OPEN_DRAIN|CHANGE|FALLING|RISING|ONLOW|ONHIGH)\s+[^\r\n]+')
if ($constants.Count -ne 12) { throw 'Production GPIO constants changed.' }
$eventTypes = [regex]::Match($arduino, '(?s)typedef uint8_t chipintelli_gpio_edge_t;.*?typedef void \(\*chipintelli_gpio_event_callback_t\)\([^;]+;')
$handler = [regex]::Match($digital, '(?s)struct InterruptHandler \{[^}]+\};')
if (-not $eventTypes.Success -or -not $handler.Success) { throw 'Production GPIO event declarations changed.' }
$functions = @(
    (Extract-Function $digital 'static chipintelli_gpio_edge_t edgeForHandler'),
    (Extract-Function $digital 'static bool configurePinMode'),
    (Extract-Function $digital 'bool pinModeOwned'),
    (Extract-Function $digital 'static void attachInterruptArgInternal')
) -join "`n"

$harness = @'
#include "Arduino.h"
#include "ci130x_gpio.h"
#include "ci130x_dpmu.h"
@CONSTANTS@
typedef void (*voidFuncPtrArg)(void *);
@EVENT_TYPES@
@HANDLER@
enum class PeripheralOwner { GPIO };
struct Claims {
    unsigned count = 0;
    constexpr bool claimPin(PeripheralOwner, uint8_t) { ++count; return true; }
};
enum Operation { Gate, Digital, Mux, OpenDrain, Pull, Direction, Output, Input,
                 Unlock, ClockSource, Lock, ReleaseCrystal };
struct Record { Operation operation; uint32_t first; uint32_t second; };
struct Harness {
    Record records[32]{};
    unsigned count = 0;
    Claims PeripheralManager{};
    InterruptHandler s_handlers[NUM_DIGITAL_PINS]{};
    uint8_t s_registeredBits[3]{};
    uint8_t s_pinForPortBit[3][8]{};
    uint32_t s_nextGeneration = 0;
    unsigned criticalDepth = 0;
    unsigned irqCalls = 0;
    gpio_base_t irqPort = PA;
    gpio_pin_t irqMask = pin_0;
    gpio_trigger_t irqTrigger = both_edges_trigger;
    uint8_t enabledPort = 255;
    Dpmu_Src_Source_Sel_t source = DPMU_SRC_USE_SYSTEM_DEFAULT;
    bool locked = true;
    bool releaseAfterInternalClock = false;

    constexpr void record(Operation operation, uint32_t first, uint32_t second) {
        records[count++] = {operation, first, second};
    }
    constexpr gpio_base_t portBase(uint8_t port) {
        return port == 0 ? PA : port == 1 ? PB : port == 2 ? PC : PD;
    }
    constexpr void scu_set_device_gate(uint32_t base, FunctionalState state) { record(Gate, base, state); }
    constexpr void dpmu_set_adio_reuse(PinPad_Name pad, ADIOResue_MODE mode) { record(Digital, pad, mode); }
    constexpr void dpmu_set_io_reuse(PinPad_Name pad, IOResue_FUNCTION mux) { record(Mux, pad, mux); }
    constexpr void dpmu_set_io_open_drain(PinPad_Name pad, FunctionalState state) { record(OpenDrain, pad, state); }
    constexpr void dpmu_set_io_pull(PinPad_Name pad, Dpmu_Io_Pull_t pull) { record(Pull, pad, pull); }
    constexpr void dpmu_set_io_direction(PinPad_Name pad, Dpmu_Io_Direction_t direction) { record(Direction, pad, direction); }
    constexpr void gpio_set_output_mode(gpio_base_t base, gpio_pin_t mask) { record(Output, base, mask); }
    constexpr void gpio_set_input_mode(gpio_base_t base, gpio_pin_t mask) { record(Input, base, mask); }
    constexpr void enterCritical() { ++criticalDepth; }
    constexpr void exitCritical() { --criticalDepth; }
    constexpr void ensureInterruptPort(uint8_t port) { enabledPort = port; }
    constexpr void gpio_clear_irq_single(gpio_base_t, gpio_pin_t) {}
    constexpr void gpio_irq_trigger_config(gpio_base_t base, gpio_pin_t mask, gpio_trigger_t trigger) {
        ++irqCalls; irqPort = base; irqMask = mask; irqTrigger = trigger;
    }
    constexpr void dpmu_unlock_cfg_config() { locked = false; record(Unlock, 0, 0); }
    constexpr void dpmu_set_src_source(Dpmu_Src_Source_Sel_t selected) { source = selected; record(ClockSource, selected, 0); }
    constexpr void dpmu_lock_cfg_config() { locked = true; record(Lock, 0, 0); }
    constexpr void dpmu_osc_pad_for_gpio(FunctionalState state) {
        releaseAfterInternalClock = source == DPMU_SRC_USE_INNER_RC && locked;
        record(ReleaseCrystal, state, 0);
    }
#define taskENTER_CRITICAL() enterCritical()
#define taskEXIT_CRITICAL() exitCritical()
@FUNCTIONS@
@CLOCK_FUNCTION@
#undef taskENTER_CRITICAL
#undef taskEXIT_CRITICAL
};

void callback(void *) {}
constexpr bool gpioOutput(uint8_t pin) {
    Harness h;
    if (!h.configurePinMode(pin, OUTPUT)) return false;
    const PinDescription &pinDescription = g_APinDescription[pin];
    return h.count == 7 &&
        h.records[0].operation == Gate && h.records[0].second == ENABLE &&
        h.records[1].operation == Digital && h.records[1].first == pinDescription.pad && h.records[1].second == DIGITAL_MODE &&
        h.records[2].operation == Mux && h.records[2].first == pinDescription.pad && h.records[2].second == FIRST_FUNCTION &&
        h.records[3].operation == OpenDrain && h.records[3].second == DISABLE &&
        h.records[4].operation == Pull && h.records[4].second == DPMU_IO_PULL_DISABLE &&
        h.records[5].operation == Direction && h.records[5].second == DPMU_IO_DIRECTION_OUTPUT &&
        h.records[6].operation == Output && h.records[6].second == (1U << pinDescription.bit);
}
constexpr bool gpioDisabled(uint8_t pin) {
    Harness h;
    return !h.configurePinMode(pin, OUTPUT) && h.count == 0;
}
constexpr bool pulledInput() {
    Harness h;
    return h.configurePinMode(PA4, INPUT_PULLUP) && h.count == 7 &&
        h.records[4].second == DPMU_IO_PULL_UP &&
        h.records[5].second == DPMU_IO_DIRECTION_INPUT &&
        h.records[6].operation == Input;
}
constexpr bool interruptMode(int mode, gpio_trigger_t trigger,
                             chipintelli_gpio_edge_t highEdge,
                             chipintelli_gpio_edge_t lowEdge) {
    Harness h;
    h.attachInterruptArgInternal(PA4, callback, nullptr, nullptr, mode, false);
    return h.irqCalls == 1 && h.irqPort == PA && h.irqMask == pin_4 &&
        h.irqTrigger == trigger && h.enabledPort == 0 && h.criticalDepth == 0 &&
        h.PeripheralManager.count == 1 && h.s_handlers[PA4].generation == 1 &&
        h.edgeForHandler(h.s_handlers[PA4], true) == highEdge &&
        h.edgeForHandler(h.s_handlers[PA4], false) == lowEdge;
}
constexpr bool clockSafety() {
    Harness h;
    h.board_clk_source_set();
    if (h.records[0].operation != Unlock || h.records[1].operation != ClockSource ||
        h.records[2].operation != Lock || !h.locked) return false;
#if USE_EXTERNAL_CRYSTAL_OSC
    return h.source == DPMU_SRC_USE_OUTSIDE_OSC && h.count == 3;
#else
    return h.source == DPMU_SRC_USE_INNER_RC && h.count == 4 &&
        h.records[3].operation == ReleaseCrystal && h.records[3].first == ENABLE &&
        h.releaseAfterInternalClock;
#endif
}

static_assert(g_APinDescription[PA0].gpioMux == FIRST_FUNCTION, "PA0 GPIO mux");
static_assert(g_APinDescription[PA0].pwmChannel == 5 && g_APinDescription[PA0].pwmMux == SECOND_FUNCTION, "PA0 PWM5 mux");
static_assert(g_APinDescription[PA1].gpioMux == FIRST_FUNCTION, "PA1 GPIO mux");
static_assert(g_APinDescription[PA1].pwmChannel == -1, "PA1 has no PWM");
static_assert(g_APinDescription[PA4].pwmChannel == 2 && g_APinDescription[PA4].pwmMux == FIFTH_FUNCTION, "PA4 PWM2 mux");
static_assert(gpioOutput(PA4), "PA4 output must select GPIO and drive the right mask");
static_assert(pulledInput(), "GPIO input pull and direction");
#if USE_EXTERNAL_CRYSTAL_OSC
static_assert(g_APinDescription[PA0].capabilities == 0 && g_APinDescription[PA1].capabilities == 0, "Protect crystal pins");
static_assert(gpioDisabled(PA0) && gpioDisabled(PA1), "Never reconfigure external crystal pins");
#else
static_assert(g_APinDescription[PA0].capabilities == (PIN_CAP_GPIO | PIN_CAP_INTERRUPT | PIN_CAP_PWM), "Internal RC PA0 capabilities");
static_assert(g_APinDescription[PA1].capabilities == (PIN_CAP_GPIO | PIN_CAP_INTERRUPT), "Internal RC PA1 capabilities");
static_assert(gpioOutput(PA0) && gpioOutput(PA1), "Internal RC crystal pads select GPIO");
#endif
static_assert(interruptMode(LOW, low_level_trigger, CHIPINTELLI_GPIO_LEVEL_LOW, CHIPINTELLI_GPIO_LEVEL_LOW), "Legacy LOW must remain a level interrupt");
static_assert(interruptMode(ONLOW, low_level_trigger, CHIPINTELLI_GPIO_LEVEL_LOW, CHIPINTELLI_GPIO_LEVEL_LOW), "ONLOW level interrupt");
static_assert(interruptMode(ONHIGH, high_level_trigger, CHIPINTELLI_GPIO_LEVEL_HIGH, CHIPINTELLI_GPIO_LEVEL_HIGH), "ONHIGH level interrupt");
static_assert(interruptMode(RISING, up_edges_trigger, CHIPINTELLI_GPIO_EDGE_RISING, CHIPINTELLI_GPIO_EDGE_RISING), "RISING interrupt");
static_assert(interruptMode(FALLING, down_edges_trigger, CHIPINTELLI_GPIO_EDGE_FALLING, CHIPINTELLI_GPIO_EDGE_FALLING), "FALLING interrupt");
static_assert(interruptMode(CHANGE, both_edges_trigger, CHIPINTELLI_GPIO_EDGE_RISING, CHIPINTELLI_GPIO_EDGE_FALLING), "CHANGE interrupt");
static_assert(clockSafety(), "Release crystal pads only after switching to internal RC");
'@

$sdkInclude = Join-Path $platformRoot 'tools/sdk/include'
$boardSources = @{
    ci1302 = 'CI-D02GS02S.c'
    ci1303 = 'CI-D03GS02S.c'
    ci1306 = 'CI-D06GT01D.c'
}
foreach ($board in @('ci1302', 'ci1303', 'ci1306')) {
    $variantRoot = Join-Path $platformRoot ('variants/' + $board)
    $variant = Read-Source ('variants/' + $board + '/variant.cpp')
    $variant = $variant.Replace('const PinDescription g_APinDescription', 'constexpr PinDescription g_APinDescription')
    $clock = Extract-Function (Read-Source ('tools/sdk/src/driver/boards/' + $boardSources[$board])) 'void board_clk_source_set'
    $unit = $harness.Replace('@CONSTANTS@', (($constants | ForEach-Object Value) -join "`n")).Replace('@EVENT_TYPES@', $eventTypes.Value).Replace('@HANDLER@', $handler.Value).Replace('@FUNCTIONS@', $functions).Replace('@CLOCK_FUNCTION@', $clock)
    foreach ($external in @(0, 1)) {
        $profileRoot = Join-Path $BuildDirectory ($board + '-external-' + $external)
        New-Item -ItemType Directory -Force -Path $profileRoot | Out-Null
        $shim = '#include <stdint.h>' + "`n" + '#include "pins_arduino.h"' + "`n"
        [IO.File]::WriteAllText((Join-Path $profileRoot 'Arduino.h'), $shim, [Text.UTF8Encoding]::new($false))
        $translationUnit = Join-Path $profileRoot 'gpio_pinmux_test.cpp'
        [IO.File]::WriteAllText($translationUnit, ($variant + "`n" + $unit), [Text.UTF8Encoding]::new($false))
        $compilerArguments = @('-std=c++17', '-fsyntax-only', '-Wall', '-Wextra', '-Werror',
            "-DUSE_EXTERNAL_CRYSTAL_OSC=$external", "-I$profileRoot", "-I$variantRoot", "-I$sdkInclude", $translationUnit)
        & $Cxx @compilerArguments
        if ($LASTEXITCODE -ne 0) { throw ('GPIO compile-time regression failed: ' + $board + ' external=' + $external) }
        Write-Host ("PASS {0} external={1}: production pinmux, GPIO, IRQ, and clock assertions" -f $board, $external)
    }
}
Write-Host 'GPIO compile-time regression: all 6 profiles passed (no physical hardware exercised).'
