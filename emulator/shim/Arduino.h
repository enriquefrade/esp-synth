#pragma once

// Host stand-in for the Arduino-ESP32 API surface used by the firmware.
// Only what firmware/synth/*.cpp and synth.ino actually call is provided.
// Behaviour lives in emulator/src/emu_hw.cpp.

#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Pins and levels ----
#define LOW 0
#define HIGH 1
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05
#define RISING 0x01
#define FALLING 0x02
#define CHANGE 0x03

#define IRAM_ATTR

typedef enum { ADC_0db = 0, ADC_2_5db, ADC_6db, ADC_11db } adc_attenuation_t;

unsigned long millis();
unsigned long micros();
void delay(unsigned long ms);

void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t level);
int digitalRead(uint8_t pin);
uint16_t analogRead(uint8_t pin);
void analogSetPinAttenuation(uint8_t pin, adc_attenuation_t attenuation);

inline int digitalPinToInterrupt(int pin) { return pin; }
void attachInterrupt(uint8_t pin, void (*isr)(), int mode);

// ---- Serial ----
class HostSerial {
public:
  void begin(unsigned long baud) { (void)baud; }
  int available();
  int read();
  size_t print(const char *s);
  size_t println(const char *s);
  int printf(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  explicit operator bool() const { return true; }
};
extern HostSerial Serial;

// ---- FreeRTOS subset ----
typedef int BaseType_t;
typedef uint32_t TickType_t;
typedef void *TaskHandle_t;
#define pdPASS 1
#define pdFAIL 0
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))  // 1 tick = 1 ms, as on the board

void vTaskDelay(TickType_t ticks);
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, uint32_t stackDepth,
                                   void *arg, unsigned priority, TaskHandle_t *handle, int core);
