// Bare easyVoice 1306 dev only, all headers disconnected. No card writes.
#include <Arduino.h>
#include <PeripheralManager.h>
#include <Servo.h>
#include <ChipIntelliIR.h>
#include <SPI.h>
#include <SD.h>
#include <stdio.h>
#include <stdarg.h>
extern "C" {
#include "FreeRTOS.h"
#include "timers.h"
#include "ci130x_pwm.h"
#include "platform_config.h"
}
#if !defined(ARDUINO_EASYVOICE_1306_DEV) || AUDIO_IN_FROM_DMIC
#error Requires the easyVoice 1306 dev board with the default analog mic
#endif
static_assert(PIN_IR_TX == PA2 && PIN_IR_RX == PA3 && PIN_IR_TIMER == 2 &&
              SCK == PD0 && MISO == PA7 && MOSI == PD1 && SS == PB0, "check variant");
static char report[3600];
static size_t used;
static unsigned passed, failed;
static unsigned long lastReport;
static const char *check(bool ok) {
  if (ok) ++passed; else ++failed;
  return ok ? "PASS" : "FAIL";
}
static void logLine(const char *state, const char *format, ...) {
  char line[170];
  va_list ap;
  va_start(ap, format);
  vsnprintf(line, sizeof line, format, ap);
  va_end(ap);
  int n = snprintf(report + used, sizeof report - used, "EVADD %s %s\r\n", state, line);
  if (n > 0 && (size_t)n < sizeof report - used) {
    Serial.print(report + used);
    used += n;
  } else {
    Serial.println("EVADD WARN report overflow");
  }
}
// Read-only SC and SPWMC registers from the SDK's pwm_register_t.
static uint32_t pwmRegister(pwm_base_t base, unsigned index) {
  return reinterpret_cast<volatile const uint32_t *>((uintptr_t)base)[index];
}
static Servo servo, second;
static void servoTest() {
  bool invalid = servo.attach(PA5, 2100, 900) == INVALID_SERVO;
  bool active = servo.attach(PA5, 1000, 2000) != INVALID_SERVO && servo.attached();
  if (!active) {
    logLine(check(false), "SERVO PA5 attach");
    return;
  }
  bool conflict = second.attach(PB2) == INVALID_SERVO && !second.attached();
  bool held = PeripheralManager.pinOwner(PA5) == PeripheralOwner::Servo &&
    PeripheralManager.resourceOwner(PeripheralResource::Pwm3) == PeripheralOwner::Servo;
  logLine(check(held && invalid && conflict), "SERVO PA5/PWM3 held=%d invalid=%d conflict_PB2=%d", held, invalid, conflict);
  uint32_t period = pwmRegister(PWM3, 3);
  bool good = period && period == get_src_clk()/16/50;
  unsigned measured[3] = {};
  for (int i=0; i<3; ++i) {
    servo.write(i * 90);
    delay(23);
    measured[i] = period ? (uint64_t(pwmRegister(PWM3, 5))*20000 + period/2) / period : 0;
    int target = 1000 + i*500;
    good = good && servo.read()==i*90 && servo.readMicroseconds()==target &&
      (int)measured[i] >= target-18 && (int)measured[i] <= target+18;
  }
  servo.writeMicroseconds(100);
  bool clamped = servo.readMicroseconds()==1000;
  servo.writeMicroseconds(3000);
  clamped = clamped && servo.readMicroseconds()==2000;
  logLine(check(good && clamped), "SERVO period=%lu compare_us=%u/%u/%u clamped=%d",
          (unsigned long)period, measured[0], measured[1], measured[2], clamped);
  servo.detach();
  bool released = !servo.attached() && digitalRead(PA5)==LOW &&
    PeripheralManager.resourceOwner(PeripheralResource::Pwm3)==PeripheralOwner::None;
  bool again = second.attach(PB2)!=INVALID_SERVO;
  second.detach();
  logLine(check(released && again && !second.attached()), "SERVO release=%d reattach_PB2=%d", released, again);
  pinMode(PA5, INPUT);
  pinMode(PB2, INPUT);
}
static void toneTest() {
  // PWM on an empty header only. No sound output through the codec.
  tone(PA6, 1000);
  bool owned = PeripheralManager.pinOwner(PA6) == PeripheralOwner::Tone;
  uint32_t period = owned ? pwmRegister(PWM4,3) : 0;
  uint32_t duty = owned ? pwmRegister(PWM4,5) : 0;
  bool blocked = servo.attach(PA6)==INVALID_SERVO;
  if (!blocked) servo.detach();
  noTone(PA6);
  bool stopped = PeripheralManager.pinOwner(PA6)==PeripheralOwner::None && digitalRead(PA6)==LOW;
  logLine(check(period && period==get_apb_clk()/1000 && duty==period*128/255 && blocked && stopped),
          "TONE PA6 1k period=%lu compare=%lu block_servo=%d off=%d", (unsigned long)period,(unsigned long)duty,blocked,stopped);
  unsigned long t = millis();
  tone(PA6, 2000, 100);
  bool started = PeripheralManager.pinOwner(PA6)==PeripheralOwner::Tone &&
    pwmRegister(PWM4,3)==get_apb_clk()/2000;
  while (millis()-t<350 && PeripheralManager.pinOwner(PA6)==PeripheralOwner::Tone) delay(2);
  unsigned long ms = millis()-t;
  stopped = PeripheralManager.resourceOwner(PeripheralResource::Pwm4)==PeripheralOwner::None && digitalRead(PA6)==LOW;
  logLine(check(started && stopped && ms>=85 && ms<200), "TONE PA6 2k start=%d auto_off=%d elapsed=%lums",started,stopped,ms);
  noTone(PA6);
  pinMode(PA6, INPUT);
}
static volatile unsigned edgeCount;
static volatile bool edgesActive;
static void generatePulse(TimerHandle_t) {
  if (edgesActive && edgeCount<8) {
    ++edgeCount;
    digitalWrite(PA6, (edgeCount&1) ? HIGH : LOW);
  }
}
static void pulseTest() {
  pinMode(PA6,OUTPUT);
  digitalWrite(PA6,LOW);
  unsigned long t=micros();
  unsigned long empty=pulseIn(PA6,HIGH,1500);
  unsigned long duration=micros()-t;
  logLine(check(!empty && duration>=1500 && duration<12000),"PULSE no_edge=%lu timeout_us=%lu", empty, duration);
  TimerHandle_t source=xTimerCreate("evpulse",pdMS_TO_TICKS(12),pdTRUE,nullptr,generatePulse);
  edgesActive=true;
  bool started=source && xTimerStart(source,pdMS_TO_TICKS(20))==pdPASS;
  unsigned long hi=started ? pulseIn(PA6,HIGH,90000) : 0;
  unsigned long lo=started ? pulseInLong(PA6,LOW,90000) : 0;
  edgesActive=false;
  bool released=source && xTimerDelete(source,pdMS_TO_TICKS(20))==pdPASS;
  pinMode(PA6,INPUT);
  logLine(check(released && hi>=8000 && hi<=16000 && lo>=8000 && lo<=16000),
    "PULSE PA6 timer GPIO self_read edges=%u high_us=%lu long_low_us=%lu",edgeCount,hi,lo);
}
static void shiftTest() {
  pinMode(PB1, OUTPUT);
  pinMode(PB2, OUTPUT);
  shiftOut(PB1,PB2,MSBFIRST,0x01);
  int msb=digitalRead(PB1);
  shiftOut(PB1,PB2,LSBFIRST,0x01);
  int lsb=digitalRead(PB1);
  bool idle=digitalRead(PB2)==LOW;
  pinMode(PB1, INPUT_PULLUP);
  delay(1);
  unsigned ones=shiftIn(PB1,PB2,MSBFIRST);
  pinMode(PB1,INPUT_PULLDOWN);
  delay(1);
  unsigned zeros=shiftIn(PB1,PB2,LSBFIRST);
  logLine(check(msb && !lsb && idle && ones==255 && !zeros && digitalRead(PB2)==LOW),
    "SHIFT PB1/PB2 out_last_msb,lsb=%d,%d in_up,down=%u,%u",msb,lsb,ones,zeros);
  pinMode(PB1,INPUT);
  pinMode(PB2,INPUT);
}
static bool sdRoute() {
  if (!SPI.begin(SCK,MISO,MOSI,SS)) return false;
  // Stabilize the empty card's MISO without touching other buses.
  bool pull=pinModeOwned(MISO, INPUT_PULLUP, PeripheralOwner::SPI);
  delay(1);
  if (pull && digitalRead(MISO)==HIGH) return true;
  SPI.end();
  return false;
}
static bool sdReleased() {
  return SPI.pinSCK()<0 && PeripheralManager.resourceOwner(PeripheralResource::SoftwareSPI)==PeripheralOwner::None &&
    PeripheralManager.pinOwner(SS)==PeripheralOwner::None;
}
static void sdTest() {
  logLine("INFO","SD no card expected, two CMD0 timeout checks (~4s)");
  if (!sdRoute()) { logLine(check(false),"SD SPI MISO pull-up"); return; }
  Sd2Card probe;
  unsigned long start=millis();
  bool ready=probe.init(SPI_HALF_SPEED,SS);
  unsigned long elapsed=millis()-start;
  unsigned error=probe.errorCode(), data=probe.errorData();
  probe.end();
  bool ok=!ready && error==SD_CARD_ERROR_CMD0 && data==0xff && elapsed>=SD_INIT_TIMEOUT && elapsed<4000 && sdReleased();
  logLine(check(ok),"SD raw ready=%d err=%u data=%u ms=%lu released=%d",ready,error,data,elapsed,sdReleased());
  if (ready || !sdRoute()) { logLine(check(false),"SD unexpected card or bus unavailable"); return; }
  start=millis();
  bool mounted=SD.begin(SS);
  elapsed=millis()-start;
  unsigned apiError=SD.cardErrorCode(), apiData=SD.cardErrorData();
  bool freed=sdReleased();
  SD.end();
  logLine(check(!mounted && elapsed>=SD_INIT_TIMEOUT && elapsed<4000 && freed),
          "SD begin mounted=%d ms=%lu released=%d",mounted,elapsed,freed);
  logLine(check(!mounted && apiError==SD_CARD_ERROR_CMD0 && apiData==0xff),
          "SD cardErrorCode=%u cardErrorData=%u expected=1,255",apiError,apiData);
}
static void infraredTest() {
  using IR = ChipIntelliIRClass;
  auto &ir=ChipIntelliIR;
  IR::NECDecodeResult result;
  uint16_t frame[67]={9000,4500};
  uint8_t bytes[]={0x10,0xef,0x20,0xdf};
  for (int bit=0;bit<32;++bit) {
    frame[2+bit*2]=560;
    frame[3+bit*2]=(bytes[bit/8] & (1U<<(bit%8))) ? 1690 : 560;
  }
  frame[66]=560;
  bool decoded=IR::decodeNEC(frame,67,result) && result.type==IR::NECFrameType::Standard &&
    result.address==0x10 && result.command==0x20;
  frame[51]=560;  // Corrupt the first bit of the command complement.
  bool rejected=!IR::decodeNEC(frame,67,result);
  logLine(check(decoded && rejected),"IR NEC synthetic decode=%d bad_complement_rejected=%d",decoded,rejected);
  if (!ir.begin()) { logLine(check(false),"IR begin err=%u",(unsigned)ir.lastError()); return; }
  bool owner=PeripheralManager.pinOwner(PA2)==PeripheralOwner::Infrared &&
    PeripheralManager.pinOwner(PA3)==PeripheralOwner::Infrared &&
    PeripheralManager.resourceOwner(PeripheralResource::Timer2)==PeripheralOwner::Infrared &&
    PeripheralManager.resourceOwner(PeripheralResource::Pwm0)==PeripheralOwner::Infrared;
  uint32_t period=pwmRegister(PWM0,3);
  logLine(check(owner && ir.begin() && period && period==get_apb_clk()/38000),
    "IR PA2/PA3 owner=%d TIMER2 PWM0 period=%lu",owner,(unsigned long)period);
  unsigned long start=millis();
  bool sent=ir.sendNEC(0x10,0x20);
  bool finished=sent && ir.waitUntilIdle(450);
  unsigned long ms=millis()-start;
  logLine(check(finished && ms>=45 && ms<180),"IR NEC TX started=%d idle=%d ms=%lu err=%u",sent,finished,ms,(unsigned)ir.lastError());
  if (!finished) return;
  bool pulled=pinModeOwned(PA3,INPUT_PULLUP,PeripheralOwner::Infrared);
  delay(2);
  if (!pulled || !digitalRead(PA3)) { logLine(check(false),"IR RX idle pull-up"); return; }
  bool active=ir.startReceive(300);
  bool stopped=active && ir.stopReceive() && ir.receiveStatus()==IR::ReceiveStatus::Idle && !ir.isBusy();
  logLine(check(stopped),"IR RX start=%d cancel=%d",active,stopped);
  if (!stopped) return;
  start=millis();
  active=ir.startReceive(70);
  while (active && ir.receiveStatus()==IR::ReceiveStatus::Receiving && millis()-start<350) delay(2);
  auto status=ir.receiveStatus();
  ms=millis()-start;
  bool expired=active && status==IR::ReceiveStatus::Timeout;
  logLine(check(expired && ms>=50 && ms<160),"IR RX idle status=%u ms=%lu",(unsigned)status,ms);
  ir.stopReceive();
  if (!expired) return;
  // Simulate the three active-low demodulated NEC repeat intervals on the
  // input itself. This exercises the GPIO IRQ, hardware timer and decoder.
  bool repeat=false;
  uint16_t raw[8]={};
  size_t n=0;
  unsigned attempts=0;
  for (; attempts<3 && !repeat; ++attempts) {
    if (!ir.startReceive(300)) break;
    pinModeOwned(PA3,INPUT_PULLDOWN,PeripheralOwner::Infrared);
    delayMicroseconds(9000);
    pinModeOwned(PA3,INPUT_PULLUP,PeripheralOwner::Infrared);
    delayMicroseconds(2250);
    pinModeOwned(PA3,INPUT_PULLDOWN,PeripheralOwner::Infrared);
    delayMicroseconds(560);
    pinModeOwned(PA3,INPUT_PULLUP,PeripheralOwner::Infrared);
    start=millis();
    while (ir.receiveStatus()==IR::ReceiveStatus::Receiving && millis()-start<350) delay(2);
    status=ir.receiveStatus();
    repeat=status==IR::ReceiveStatus::Ready && ir.readRaw(raw,8,n) && n==3 &&
      IR::decodeNEC(raw,n,result) && result.type==IR::NECFrameType::Repeat;
    ir.stopReceive();
  }
  logLine(check(repeat),"IR RX pull_repeat status=%u n=%u us=%u,%u,%u tries=%u",
          (unsigned)status,(unsigned)n,raw[0],raw[1],raw[2],attempts);
}
void setup() {
  Serial.begin(115200);
  delay(1600);
  unsigned long start=millis();
  logLine("START","easyvoice_1306_dev empty headers");
  servoTest();
  toneTest();
  pulseTest();
  shiftTest();
  sdTest();
  infraredTest();
  logLine("SKIP","external servo motion, waveform accuracy, optical IR, real card/filesystem, external input");
  logLine("END","pass=%u fail=%u ms=%lu replay=? or 8s",passed,failed,millis()-start);
  lastReport=millis();
}
void loop() {
  if ((Serial.available() && Serial.read()=='?') || millis()-lastReport>=8000) {
    Serial.print(report);
    lastReport=millis();
  }
  delay(10);
}
