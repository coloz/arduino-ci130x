// Bare easyVoice 1306 dev ONLY. USB, onboard analog mic and speaker.
// No filesystem, EEPROM or flash access. Leave all other headers unplugged.
#include <Arduino.h>
#include <PeripheralManager.h>
#include <ChipIntelliTimer.h>
#include <Wire.h>
#include <SPI.h>
#include <stdarg.h>
#include <stdio.h>
extern "C" {
#include "ci130x_uart.h"
#include "ci130x_pwm.h"
#include "platform_config.h"
}
#if !defined(ARDUINO_EASYVOICE_1306_DEV) || AUDIO_IN_FROM_DMIC
#error This test requires easyVoice 1306 dev with the onboard analog microphone
#endif
static_assert(LED_BUILTIN == PD4 && SDA == PB3 && SCL == PB4 &&
    TX1 == PB7 && RX1 == PC0 && TX2 == PB1 && RX2 == PB2 &&
    SCK == PD0 && MISO == PA7 && MOSI == PD1 && SS == PB0, "unexpected route");

// Replay the complete report for a serial monitor opened after reset.
static char transcript[6200];
static size_t used;
static unsigned passed, failed;
static void record(const char *status, const char *fmt, ...) {
  char item[164];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(item, sizeof item, fmt, ap);
  va_end(ap);
  int n = snprintf(transcript + used, sizeof transcript - used, "EVPER %s %s\r\n", status, item);
  if (n > 0 && (size_t)n < sizeof transcript - used) {
    Serial.print(transcript + used);
    used += n;
  } else Serial.println("EVPER WARN transcript full");
}
static const char *check(bool ok) {
  if (ok) ++passed; else ++failed;
  return ok ? "PASS" : "FAIL";
}
static void clocks() {
  const uint32_t cpu = get_ipcore_clk(), apb = get_apb_clk(), sys = get_systick_clk();
  record(check(cpu && apb && sys && get_osc_clk()), "CLOCK_HZ cpu=%lu ahb=%lu apb=%lu tick=%lu osc=%lu nominal=%lu",
      (unsigned long)cpu,(unsigned long)get_ahb_clk(),(unsigned long)apb,
      (unsigned long)sys,(unsigned long)get_osc_clk(),(unsigned long)F_CPU);
  unsigned long t = micros();
  delayMicroseconds(1000);
  unsigned long us = micros()-t;
  t = millis();
  delay(100);
  unsigned long ms = millis()-t;
  record(check(us >= 999 && us < 4000 && ms >= 95 && ms < 160), "DELAY 1000us=%lu 100ms=%lu",us,ms);
}
static void ledTest() {
  pinMode(LED_BUILTIN, OUTPUT);
  unsigned good = 0;
  for (unsigned i=0;i<3;++i) {
    digitalWrite(LED_BUILTIN,HIGH); delay(180); good += digitalRead(LED_BUILTIN)==HIGH;
    digitalWrite(LED_BUILTIN,LOW);  delay(180); good += digitalRead(LED_BUILTIN)==LOW;
  }
  pinMode(LED_BUILTIN,INPUT);
  record(check(good==6), "LED PD4 readback=%u/6 visual=3_blinks_manual", good);
}
static void gpioTest() {
  const uint8_t pins[] = {PA2,PA3,PA5,PA6,PA7,PB0,PB1,PB2,PB7,PC0,PC1,PC2,PC3,PD0,PD1,PD3};
  unsigned long badOut=0, badPull=0;
  for (uint8_t p : pins) {
    pinMode(p,OUTPUT);
    digitalWrite(p,LOW); delayMicroseconds(25); int l=digitalRead(p);
    digitalWrite(p,HIGH); delayMicroseconds(25); int h=digitalRead(p);
    digitalToggle(p); delayMicroseconds(25); int t=digitalRead(p);
    pinMode(p,INPUT_PULLUP); delayMicroseconds(180); int up=digitalRead(p);
    pinMode(p,INPUT_PULLDOWN); delayMicroseconds(180); int down=digitalRead(p);
    pinMode(p,INPUT);
    if (l || !h || t) badOut |= 1UL<<p;
    if (!up || down) badPull |= 1UL<<p;
    if (l || !h || t || !up || down) record("INFO","P%c%u low,high,toggle=%d%d%d pullUD=%d%d",
        'A'+p/8,p%8,l,h,t,up,down);
  }
  record(check(!badOut), "GPIO pins=%u badMask=0x%lx", (unsigned)sizeof pins, badOut);
  record(check(!badPull), "PULL pins=%u badMask=0x%lx", (unsigned)sizeof pins, badPull);
}
static void pwmTest() {
  const uint8_t pins[] = {PA2, PA3, PB1, PA5, PA6, PB4};
  const pwm_base_t bases[] = {PWM0,PWM1,PWM2,PWM3,PWM4,PWM5};
  analogWriteFrequency(1000);
  analogWriteResolution(8);
  for (unsigned i=0;i<6;++i) {
    uint8_t p=pins[i];
    analogWrite(p,64);
    if (PeripheralManager.pinOwner(p)!=PeripheralOwner::AnalogWrite || g_APinDescription[p].pwmChannel != (int)i) {
      record(check(false),"PWM%u not claimed",i);
      analogWrite(p,0); pinMode(p,INPUT);
      continue;
    }
    // SDK pwm_register_t read-only offsets: SC, CC, SPWMC at 0x0c, 0x10, 0x14.
    const volatile uint32_t *reg = reinterpret_cast<const volatile uint32_t *>((uintptr_t)bases[i]);
    delayMicroseconds(80);
    unsigned long period=reg[3], a=reg[4], d1=reg[5];
    delayMicroseconds(117);
    unsigned long b=reg[4];
    analogWrite(p,192);
    delayMicroseconds(80);
    unsigned long d2=reg[5];
    analogWrite(p,255); delayMicroseconds(20); int hi=digitalRead(p);
    analogWrite(p,0); delayMicroseconds(20); int lo=digitalRead(p);
    pinMode(p,INPUT);
    bool good=period && period==get_apb_clk()/1000 && a!=b && d1==period*64/255 &&
        d2==period*192/255 && hi && !lo && PeripheralManager.pinOwner(p)!=PeripheralOwner::AnalogWrite;
    record(check(good),"PWM%u P%c%u period=%lu count=%lu,%lu duty=%lu,%lu end=%d%d",i,'A'+p/8,p%8,period,a,b,d1,d2,hi,lo);
  }
}
static void adcTest() {
  const uint8_t pins[]={A1,A2,A3};
  analogReadResolution(12);
  for (uint8_t p : pins) {
    int low=4096, high=-1, errors=0, last=0;
    for (int i=0;i<8;++i) {
      int v=analogRead(p);
      if (v<low) low=v;
      if (v>high) high=v;
      int err=analogReadLastError();
      if (err || v<0 || v>4095) { last=err; ++errors; }
    }
    pinMode(p,INPUT);
    record(check(errors==0),"ADC PC%u floating n=8 range=%d..%d errors=%d last=%d",p-PC0,low,high,errors,last);
  }
  record(check(analogReadPowerDown()),"ADC powerdown");
}
static void uartTest(HardwareSerial &port, unsigned number) {
  UART_TypeDef *controller = number==1 ? UART1 : UART2;
  uint8_t tx=number==1 ? TX1 : TX2, rx=number==1 ? RX1 : RX2;
  const uint8_t test[]={0x55,0xaa,0x00,0xff,0x80,0x01,0x7e,0x42};
  port.begin(115200);
  if (!port) { record(check(false),"UART%u begin err=%u",number,(unsigned)port.lastError()); return; }
  UART_CRConfig(controller, UART_LoopBackE, ENABLE);
  delay(3);
  for (unsigned i=0;i<128 && port.available();++i) port.read();
  size_t sent=port.write(test,sizeof test,100);
  bool flushed=port.flush(100);
  unsigned n=0, match=0;
  for (unsigned i=0; i<sizeof test && port.waitReadable(100); ++i) {
    int v=port.read();
    if (v<0) break;
    ++n;
    if (v==test[i]) ++match;
  }
  UART_CRConfig(controller, UART_LoopBackE, DISABLE);
  port.end();
  pinMode(tx,INPUT); pinMode(rx,INPUT);
  record(check(sent==sizeof test && flushed && match==sizeof test && !port),
      "UART%u loopback 115200 sent=%u flush=%d rx=%u matched=%u/8",number,(unsigned)sent,flushed,n,match);
}
static void wireTest() {
  pinMode(SDA,INPUT); pinMode(SCL,INPUT); delay(1);
  int sda=digitalRead(SDA), scl=digitalRead(SCL);
  record(check(sda && scl),"I2C idle SDA=%d SCL=%d",sda,scl);
  if (!sda || !scl || !Wire.begin()) { record(check(false),"I2C unavailable"); return; }
  bool collision=SPI.begin(SCK,SDA,MOSI,SS);
  bool guard=!collision && PeripheralManager.lastConflict().error==PeripheralError::PinBusy &&
      PeripheralManager.pinOwner(SDA)==PeripheralOwner::Wire;
  record(check(guard),"CONFLICT SPI MISO on active SDA rejected=%d",!collision);
  if (collision) SPI.end();
  Wire.setWireTimeout(20000,true);
  for (uint32_t hz=100000;hz<=400000;hz*=4) {
    unsigned nack=0,ack=0,other=0,last=0;
    Wire.clearWireTimeoutFlag();
    bool started=Wire.setClock(hz) && Wire.getClock()==hz;
    unsigned long then=millis();
    if (started) for (int addr=8;addr<=0x77 && millis()-then<750;++addr) {
      if (Wire.probe(addr)) { ++ack; record("INFO","I2C ACK 0x%x",addr); }
      else if (Wire.lastError()==2) ++nack;
      else { ++other; last=Wire.lastError(); if (other>=3) break; }
    }
    record(check(started && nack==112 && !Wire.getWireTimeoutFlag()),
       "I2C %lukHz empty ack=%u nack=%u err=%u last=%u timeout=%d",(unsigned long)(hz/1000),ack,nack,other,last,Wire.getWireTimeoutFlag());
  }
  Wire.end();
  pinMode(SDA,INPUT); pinMode(SCL,INPUT);
}
static void spiTest() {
  bool started=SPI.begin();
  unsigned idle=0;
  if (started) {
    for (uint8_t mode=0;mode<4;++mode) {
      SPI.beginTransaction(SPISettings(100000, MSBFIRST, mode));
      digitalWrite(SS,LOW);
      (void)SPI.transfer(0xA5);
      digitalWrite(SS,HIGH);
      SPI.endTransaction();
      if (digitalRead(SS) && digitalRead(SCK)==(mode>>1)) ++idle;
    }
    SPI.end();
  }
  record(check(started && idle==4),"SPI default SS,SCK idle=%u/4 MISO=floating",idle);
  // Same clock/data out/CS, MISO on board SDA with the known 4.7k pullup.
  started=SPI.begin(SCK,SDA,MOSI,SS);
  unsigned high=0;
  if (started) {
    for (uint8_t i=0;i<8;++i) {
      SPI.beginTransaction(SPISettings(100000,(i&4)?LSBFIRST:MSBFIRST,i&3));
      digitalWrite(SS,LOW);
      if (SPI.transfer16(0xA55A)==0xffff) ++high;
      digitalWrite(SS,HIGH);
      SPI.endTransaction();
    }
    SPI.end();
  }
  record(check(started && high==8), "SPI MSB/LSB modes=0..3 MISO=PB3 0xFFFF=%u/8",high);
}
static ChipIntelliTimer timers[3];
static uint32_t tickCount[3], irqCount[3];
static const uint8_t irqPins[]={PA3,PB2,PC1};
static unsigned long startMs, lastReport;
static unsigned step;
static bool done;
static void countEvent(void *context) { ++*static_cast<uint32_t *>(context); }
void setup() {
  Serial.begin(115200);
  delay(1600);
  record("START","easyvoice_1306_dev bare board");
  clocks(); ledTest(); gpioTest(); pwmTest(); adcTest();
  uartTest(Serial1,1); uartTest(Serial2,2);
  wireTest(); spiTest();
  record("INFO","starting TIMER0..2 and pull-generated GPIO CHANGE");
  gpioInterruptClearStats();
  for (int i=0;i<3;++i) {
    uint8_t p=irqPins[i];
    attachInterruptArg(p,countEvent,&irqCount[i],CHANGE);
    pinMode(p,INPUT_PULLDOWN);
  }
  for (int i=0;i<3;++i) timers[i].begin((uint8_t)i,10000UL*(i+1),countEvent,&tickCount[i],true);
  startMs=millis();
}
void loop() {
  unsigned long elapsed=millis()-startMs;
  if (done) {
    if (millis()-lastReport>=6000) {
      Serial.print(transcript);
      lastReport=millis();
    }
    return;
  }
  if (step<9 && elapsed>=40*(step+1)) {
    if (step==0) {
      for(int i=0;i<3;++i) irqCount[i]=0;
    } else {
      for(uint8_t pin : irqPins) pinMode(pin,(step&1)?INPUT_PULLUP:INPUT_PULLDOWN);
    }
    ++step;
  }
  if (elapsed<600) return;
  for (int i=0;i<3;++i) {
    timers[i].stop();
    detachInterrupt(irqPins[i]);
    pinMode(irqPins[i],INPUT);
  }
  for (int i=0;i<3;++i) {
    unsigned expected=elapsed/(10*(i+1));
    bool ok=timers[i].begun() && tickCount[i]+2>=expected && tickCount[i]<=expected+2;
    record(check(ok),"TIMER%d period=%dms count=%lu expected=%u err=%u",i,10*(i+1),(unsigned long)tickCount[i],expected,(unsigned)timers[i].lastError());
    timers[i].end();
    record(check(irqCount[i]==8),"IRQ P%c%u pull_CHANGE=%lu expected=8",'A'+i,irqPins[i]%8,(unsigned long)irqCount[i]);
  }
  chipintelli_gpio_interrupt_stats_t stat=gpioInterruptStats();
  record(check(!stat.dropped),"IRQ dispatched=%lu dropped=%lu maxISR=%luus",
      (unsigned long)stat.dispatched,(unsigned long)stat.dropped,(unsigned long)stat.maxIsrMicros);
  record("SKIP","external UART/SPI/I2C devices, calibrated ADC, scope PWM, external IRQ");
  record("END","pass=%u fail=%u elapsed=%lums repeat=6s",passed,failed,elapsed);
  done=true;
  lastReport=millis();
}
