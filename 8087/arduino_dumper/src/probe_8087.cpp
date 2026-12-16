// Standalone Giga / 808x shield. The 8086 socket must be empty for a run.
// scripts/probe_8087.py sends one command per uninterrupted capture.
#ifdef STANDALONE_8087
#include <Arduino.h>
#include <USB/PluggableUSBSerial.h>
#include <gpio_pins.h>
#include <cstdio>
#include <cstring>

namespace {

constexpr unsigned MAX_CLOCKS = 8192;
constexpr unsigned RESET_CLOCKS = 16;  // Minimum assertion before release
constexpr unsigned CLOCK_TICKS = 158;  // 480 MHz Cortex-M7 counter
constexpr unsigned HIGH_TICKS = 58;
constexpr unsigned FETCH_START = 32;

struct Stimulus {
  unsigned qs0, qs1;  // Six clocks, most significant bit first
  unsigned start, count;
  unsigned bias, bhe, tail;
  unsigned fetches, post, phase;
  unsigned release;
};

// Keep GPIO reads in the clock loop. Unpack bits and service USB after reset.
struct Sample {
  uint32_t tick;
  uint16_t portJ, portG, portK, portB, portA, portC, portH, portI, portE;
};

Sample samples[MAX_CLOCKS];
uint32_t queuePins[MAX_CLOCKS];

void prepare(const Stimulus& s) {
  // Weak bias only. AD0..15 and A16..19 never become outputs.
  for (unsigned bit = 0; bit < 16; ++bit) {
    pinMode(22 + bit, (s.bias & (1u << bit)) ? INPUT_PULLUP : INPUT_PULLDOWN);
  }
  
  pinMode(17, s.bhe ? INPUT_PULLUP : INPUT_PULLDOWN);

  for (unsigned i = 0; i < s.count; ++i) {
    unsigned qs = 0;
    if (i >= s.start + 6) {
      const unsigned offset = i - s.start - 6;
      qs = offset < 16 ? (s.post >> (2 * offset)) & 3 : s.tail;
    } else if (i >= s.start) {
      const unsigned shift = s.start + 5 - i;
      qs = ((s.qs0 >> shift) & 1) | (((s.qs1 >> shift) & 1) << 1);
    }
    // D9 = PB9 (QS0), D8 = PB8 (QS1). Change both in one write.
    queuePins[i] = ((qs & 1) ? BIT09 : CLR_BIT09) | ((qs & 2) ? BIT08 : CLR_BIT08);
  }
  
  pinMode(8, OUTPUT);
  pinMode(9, OUTPUT);
  
  GPIOB->BSRR = CLR_BIT08 | CLR_BIT09;
  
  if (s.fetches) {
    // Simulate code fetch status (100) before any queue operation.
    // Keep S2 pulled up, return S0 and S1 to inputs before the trial.
    pinMode(14, OUTPUT);
    pinMode(15, OUTPUT);
    GPIOG->BSRR = BIT14;
    GPIOC->BSRR = BIT07;
    GPIOG->PUPDR = (GPIOG->PUPDR & ~(3u << 28)) | (1u << 28);
    GPIOC->PUPDR = (GPIOC->PUPDR & ~(3u << 14)) | (1u << 14);
  }

  delayMicroseconds(50);
}

inline void sampleData(Sample& sample) {
  sample.portJ = GPIOJ->IDR;
  sample.portG = GPIOG->IDR;
  sample.portK = GPIOK->IDR;
}

template<bool sampleHigh>
void capture(const Stimulus& s) {
  const unsigned fetchEnd = FETCH_START + s.fetches * 4;
  const uint32_t idleG = GPIOG->MODER & ~(3u << 28);
  const uint32_t idleC = GPIOC->MODER & ~(3u << 14);
  const uint32_t saved = __get_PRIMASK();
  
  __disable_irq();
  
  for (unsigned i = 0; i < s.count; ++i) {
    Sample& sample = samples[i];
    
    if (i >= FETCH_START && i < fetchEnd && (i & 1) == 0) {
      const bool fetch = (i - FETCH_START) % 4 < 2;
      GPIOG->BSRR = fetch ? CLR_BIT14 : BIT14;
      GPIOC->BSRR = fetch ? CLR_BIT07 : BIT07;
    } else if (s.fetches && i == fetchEnd) {
      GPIOG->MODER = idleG;
      GPIOC->MODER = idleC;
    }
    
    if (i == s.release) {
      GPIOA->BSRR = CLR_BIT07;
    }
    
    GPIOB->BSRR = queuePins[i];
    sample.tick = DWT->CYCCNT;
    GPIOJ->BSRR = BIT08; // CLK high
    
    if (sampleHigh) {
      sampleData(sample);
    } else {
      sample.portA = GPIOA->IDR;
      sample.portB = GPIOB->IDR;
      sample.portC = GPIOC->IDR;
    }
    
    while (DWT->CYCCNT - sample.tick < HIGH_TICKS) {}
    
    GPIOJ->BSRR = CLR_BIT08; // CLK low
    sample.portH = GPIOH->IDR;
    sample.portI = GPIOI->IDR;
    sample.portE = GPIOE->IDR;
    
    if (sampleHigh) {
      sample.portA = GPIOA->IDR;
      sample.portB = GPIOB->IDR;
      sample.portC = GPIOC->IDR;
    } else {
      sampleData(sample);
    }
    
    while (DWT->CYCCNT - sample.tick < CLOCK_TICKS - 14) {}
  }
  
  // Terminate the trial with a clocked reset before releasing QS.
  GPIOA->BSRR = BIT07;
  GPIOB->BSRR = CLR_BIT08 | CLR_BIT09;
  
  for (unsigned i = 0; i < RESET_CLOCKS; ++i) {
    const uint32_t tick = DWT->CYCCNT;
    GPIOJ->BSRR = BIT08;
    while (DWT->CYCCNT - tick < HIGH_TICKS) {}
    GPIOJ->BSRR = CLR_BIT08;
    while (DWT->CYCCNT - tick < CLOCK_TICKS) {}
  }
  
  __set_PRIMASK(saved);
  
  pinMode(9, INPUT);
  pinMode(8, INPUT);
  
  if (s.fetches) {
    pinMode(14, INPUT_PULLUP);
    pinMode(15, INPUT_PULLUP);
  }
}

uint32_t pack(const Sample& s) {
  // D22..D41, in the same order as the 808x shield address bus.
  const uint32_t ad = ((s.portJ >> 12) & 1) | ((s.portG >> 12 & 1) << 2)
    | ((s.portG >> 13 & 1) << 1) | ((s.portJ >> 14 & 1) << 4)
    | ((s.portJ >> 15 & 1) << 6);
  uint32_t value = ad;
  
  for (unsigned i = 0; i < 7; ++i) {
    value |= (s.portJ >> i & 1) << (3 + 2 * i);
  }
  for (unsigned i = 0; i < 4; ++i) {
    value |= (s.portK >> (3 + i) & 1) << (8 + 2 * i);
  }
  
  value |= (s.portJ >> 7 & 1) << 16;
  value |= (s.portI >> 14 & 1) << 17;
  value |= (s.portE >> 6 & 1) << 18;
  value |= (s.portK >> 7 & 1) << 19;
  value |= (s.portG >> 14 & 1) << 20; // S0
  value |= (s.portC >> 7 & 1) << 21;  // S1
  value |= (s.portH >> 13 & 1) << 22; // S2
  value |= (s.portI >> 9 & 1) << 23;  // BHE
  value |= (s.portB >> 9 & 1) << 24;  // QS0
  value |= (s.portB >> 8 & 1) << 25;  // QS1
  value |= (s.portB >> 4 & 1) << 26;  // BUSY
  value |= (s.portA >> 2 & 1) << 27;  // RQ/GT
  value |= (s.portA >> 7 & 1) << 28;  // RESET
  
  return value;
}

void command(const char* line) {
  if (strcmp(line, "ID") == 0) {
    _SerialUSB.println("GIGA-8087-QS 3");
    return;
  }

  Stimulus s{};
  char extra;
  
  if (sscanf(line, "RUN8087 %u %u %u %u %u %u %u %u %u %u %u %c", &s.qs0, &s.qs1, &s.start,
             &s.count, &s.bias, &s.bhe, &s.tail, &s.fetches, &s.post, &s.phase, &s.release, &extra) != 11 ||
      s.qs0 > 63 || s.qs1 > 63 || s.count > MAX_CLOCKS || s.count < RESET_CLOCKS + 6 ||
      s.start > s.count - 6 || s.bias > 65535 || s.bhe > 1 || s.tail > 3 || s.phase > 1 ||
      s.release < RESET_CLOCKS || s.release > s.count || s.fetches > 3 ||
      (s.fetches && (s.release != RESET_CLOCKS || s.start <= FETCH_START + s.fetches * 4))) {
    _SerialUSB.println("ERR stimulus");
    return;
  }
  
  if (!(DWT->CTRL & DWT_CTRL_CYCCNTENA_Msk)) {
    _SerialUSB.println("ERR cycle counter");
    return;
  }
  
  prepare(s);
  
  if (s.phase) {
    capture<true>(s);
  } else {
    capture<false>(s);
  }
  
  _SerialUSB.print("DATA ");
  _SerialUSB.print(s.count);
  _SerialUSB.print(" ");
  _SerialUSB.println(SystemCoreClock);
  
  // One little-endian (elapsed core ticks, pin levels) pair per clock.
  uint32_t block[62];
  unsigned used = 0;
  
  for (unsigned i = 0; i < s.count; ++i) {
    block[used++] = samples[i].tick - samples[0].tick;
    block[used++] = pack(samples[i]);

    if (used == 62 || i + 1 == s.count) {
      if (!_SerialUSB.connected()) {
        return;
      }
      _SerialUSB.write(reinterpret_cast<const uint8_t*>(block), used * sizeof(uint32_t));
      used = 0;
    }
  }
  _SerialUSB.println("END");
}
} // namespace

void setup() {
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  
  pinMode(5, OUTPUT);
  digitalWrite(5, HIGH); // RESET
  pinMode(4, OUTPUT);
  digitalWrite(4, LOW);
  pinMode(6, OUTPUT);
  digitalWrite(6, HIGH); // READY
  pinMode(A0, OUTPUT);
  digitalWrite(A0, HIGH); // Disable 8288 commands
  pinMode(A1, OUTPUT);
  digitalWrite(A1, LOW);
  pinMode(3, INPUT_PULLUP);
  pinMode(7, INPUT);
  pinMode(8, INPUT);
  pinMode(9, INPUT);

  for (unsigned pin = 14; pin <= 16; ++pin) {
    pinMode(pin, INPUT_PULLUP); // Passive
  }
  for (unsigned pin = 38; pin <= 41; ++pin) {
    pinMode(pin, INPUT_PULLDOWN);
  }
}

void loop() {
  static char line[80];
  static unsigned length = 0;
  static bool overflow = false;
  
  if (!_SerialUSB.connected()) {
    length = 0;
    overflow = false;
    return;
  }
  
  while (_SerialUSB.available()) {
    const int c = _SerialUSB.read();
    if (c == '\n') {
      line[length] = 0;
      if (!overflow) {
        command(line);
      }
      length = 0;
      overflow = false;
    } else if (c != '\r') {
      if (c < 32 || c > 126 || length >= sizeof(line) - 1) {
        overflow = true;
      } else {
        line[length++] = char(c);
      }
    }
  }
}
#endif
