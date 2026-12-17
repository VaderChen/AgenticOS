// AgenticOS UART 測試韌體。僅用 UART0，不驅動板上其他接腳。
#include <Arduino.h>

static char line[64];
static size_t used;
static bool invalid;
static uint32_t lastHeartbeat;

static void respond() {
  line[used] = 0;
  if (invalid) Serial.println("ERR INVALID");
  else if (!strcmp(line, "PING")) Serial.println("PONG AgenticUART/1");
  else if (!strcmp(line, "INFO")) {
    Serial.printf("INFO chip=%s cores=%u flash=%lu uptime_ms=%lu\r\n",
                  ESP.getChipModel(), (unsigned)ESP.getChipCores(),
                  (unsigned long)ESP.getFlashChipSize(), millis());
  } else if (!strncmp(line, "ECHO ", 5)) Serial.println(line + 5);
  else if (used) Serial.println("HELP PING INFO ECHO");
  invalid = false;
  used = 0;
}

void setup() {
  Serial.begin(115200);
  Serial.println("READY AgenticUART/1");
  lastHeartbeat = millis();
}

void loop() {
  for (unsigned n = 0; n < 64 && Serial.available(); ++n) {
    const int c = Serial.read();
    if (c == '\r' || c == '\n') respond();
    else if (c < 32 || c > 126 || used >= sizeof(line) - 1) invalid = true;
    else if (!invalid) line[used++] = (char)c;
  }
  const uint32_t now = millis();
  if (now - lastHeartbeat >= 5000) {
    Serial.printf("ALIVE AgenticUART/1 %lu\r\n", (unsigned long)now);
    lastHeartbeat = now;
  }
  delay(1);
}
