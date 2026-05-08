#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <SdFat.h>
#include <IRremote.h>
#include <ESP_I2S.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <RTClib.h>
#include <or.onsare-project-1_inferencing.h>

// Pin definitions
#define SD_CS_PIN 21
#define IR_RECEIVE_PIN A0
#define PDM_CLK_PIN 42
#define PDM_DATA_PIN 41
#define BUZZER_PIN D3

// OLED
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
#define OLED_ADDR 0x3C

// Audio parameters
#define SAMPLE_RATE EI_CLASSIFIER_FREQUENCY
#define SAMPLE_COUNT EI_CLASSIFIER_RAW_SAMPLE_COUNT
#define WARMUP_MS 30
#define CAPTURE_CHUNK 2048
#define CONFIDENCE_THRESHOLD 0.8f
#define VOICE_ATTEMPTS 4

// IR debounce
#define IR_DEBOUNCE_MS 250

// Files
static const char *CFG_FILE = "lock_config.txt";
static const char *LOG_FILE = "unlock_log.txt";

// Vocabulary
static const char *COLOURS[7] = {
    "Blue", "Cyan", "Green", "Magenta", "Red", "White", "Yellow"};

// Inference buffer
typedef struct
{
  int16_t *buffer;
  uint8_t buf_ready;
  uint32_t buf_count;
  uint32_t n_samples;
} inference_t;

// Globals
SdFat SD;
File32 myFile;
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
RTC_PCF8563 rtc;
bool rtcOK = false;

static I2SClass i2s;
static inference_t inference;
static int16_t capture_buf[CAPTURE_CHUNK];
static bool record_status = false;

// Forward declarations
static bool i2s_init();
static bool inference_start(uint32_t n_samples);
static void inference_end();
static bool inference_record();
static void capture_task(void *arg);
static void audio_callback(uint32_t n_bytes);
static int get_audio_signal_data(size_t offset, size_t length, float *out_ptr);

// Buzzer feedback
static void buzzTick()
{
  tone(BUZZER_PIN, 1500, 40);
}

static void buzzSuccess()
{
  tone(BUZZER_PIN, 880, 120);
  delay(140);
  tone(BUZZER_PIN, 1320, 200);
  delay(220);
  noTone(BUZZER_PIN);
}

static void buzzFail()
{
  tone(BUZZER_PIN, 220, 300);
  delay(330);
  tone(BUZZER_PIN, 220, 300);
  delay(330);
  noTone(BUZZER_PIN);
}

// OLED helpers
static void displayBanner(const char *line)
{
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(line);
  display.display();
}

static void showLocked()
{
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(3);
  display.setCursor(28, 8);
  display.print("LOCK");
  display.setTextSize(1);
  display.setCursor(0, 50);
  display.print("Enter 4-digit code");
  display.display();
}

static void showCodeEntry(const String &entered)
{
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("CODE ENTRY");
  display.setTextSize(3);
  const int charW = 18;
  const int gap = 4;
  const int totalW = 4 * charW + 3 * gap; 
  const int startX = (SCREEN_WIDTH - totalW) / 2;
  for (int i = 0; i < 4; i++)
  {
    display.setCursor(startX + i * (charW + gap), 22);
    if (i < (int)entered.length())
      display.print(entered[i]);
    else
      display.print('_');
  }
  display.setTextSize(1);
  display.setCursor(0, 56);
  display.print("Digits: ");
  display.print((int)entered.length());
  display.print('/');
  display.print(4);
  display.display();
}

static void showVoicePrompt(int idx)
{
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("VOICE STAGE");
  display.setTextSize(2);
  display.setCursor(0, 16);
  display.print("Speak #");
  display.print(idx);
  display.setTextSize(1);
  display.setCursor(0, 40);
  display.print("From the colour list");
  display.setCursor(0, 56);
  display.print("Listening...");
  display.display();
}

static void showVoiceAttempt(int n, int max)
{
  display.fillRect(0, 56, 128, 8, SSD1306_BLACK);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 56);
  display.print("Attempt ");
  display.print(n);
  display.print('/');
  display.print(max);
  display.display();
}

static void showResult(bool unlocked)
{
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  if (unlocked)
  {
    display.setTextSize(2);
    display.setCursor(8, 24);
    display.print("UNLOCKED");
  }
  else
  {
    display.setTextSize(2);
    display.setCursor(20, 8);
    display.print("ACCESS");
    display.setCursor(20, 32);
    display.print("DENIED");
  }
  display.display();
}

// RTC / Logging
static String timestampNow()
{
  char buf[24];
  if (rtcOK)
  {
    DateTime now = rtc.now();
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d:%02d:%02d:%02d",
             now.year() % 100, now.month(), now.day(),
             now.hour(), now.minute(), now.second());
  }
  else
  {
    uint32_t s = millis() / 1000;
    snprintf(buf, sizeof(buf), "00:00:00:%02lu:%02lu:%02lu",
             (unsigned long)((s / 3600) % 24),
             (unsigned long)((s / 60) % 60),
             (unsigned long)(s % 60));
  }
  return String(buf);
}

static void clearLog()
{
  myFile = SD.open(LOG_FILE, O_WRITE | O_CREAT | O_TRUNC);
  if (myFile)
    myFile.close();
}

static void appendLog(const char *stage, const char *result, const String &detail)
{
  myFile = SD.open(LOG_FILE, O_RDWR | O_CREAT | O_AT_END);
  if (!myFile)
    return;
  myFile.print(timestampNow());
  myFile.print(',');
  myFile.print(stage);
  myFile.print(',');
  myFile.print(result);
  myFile.print(',');
  myFile.println(detail);
  myFile.close();
}

// SD config helpers
bool writeToSD(const char *filename, const char *content)
{
  myFile = SD.open(filename, O_WRITE | O_CREAT | O_TRUNC);
  if (!myFile)
  {
    Serial.print("error opening ");
    Serial.println(filename);
    return false;
  }
  myFile.println(content);
  myFile.close();
  return true;
}

String readFromSD(const char *filename)
{
  myFile = SD.open(filename);
  if (!myFile)
  {
    Serial.print("error opening ");
    Serial.println(filename);
    return String("");
  }
  String code = myFile.readStringUntil('\n').substring(5);
  code.trim();
  myFile.close();
  return code;
}

// IR input
String getEnteredCode()
{
  static const char numArr[10] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  static const int hexArr[10] = {0x16, 0x0C, 0x18, 0x5E, 0x08, 0x1C, 0x5A, 0x42, 0x52, 0x4A};
  String code = "";
  showCodeEntry(code);
  unsigned long lastDigitMs = 0;

  while (code.length() < 4)
  {
    if (IrReceiver.decode())
    {
      bool isRepeat = IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT;
      uint16_t cmd = IrReceiver.decodedIRData.command;
      IrReceiver.resume();

      if (isRepeat)
        continue;
      if (millis() - lastDigitMs < IR_DEBOUNCE_MS)
        continue;

      for (int i = 0; i < 10; i++)
      {
        if (cmd == hexArr[i])
        {
          code += numArr[i];
          buzzTick();
          showCodeEntry(code);
          Serial.print("Received: ");
          Serial.println(numArr[i]);
          lastDigitMs = millis();
          break;
        }
      }
    }
    delay(5); // yield without long blocking
  }
  return code;
}

// PDM initialisation
static bool i2s_init()
{
  i2s.setPinsPdmRx(PDM_CLK_PIN, PDM_DATA_PIN);
  bool ok = i2s.begin(I2S_MODE_PDM_RX, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
  if (!ok)
  {
    Serial.println("[ERROR] i2s.begin() failed.");
    return false;
  }
  const size_t warmup_samples = (size_t)(SAMPLE_RATE * WARMUP_MS / 1000);
  char *discard = (char *)malloc(warmup_samples * sizeof(int16_t));
  if (discard)
  {
    i2s.readBytes(discard, warmup_samples * sizeof(int16_t));
    free(discard);
  }
  return true;
}

// Fill inference buffer
static void audio_callback(uint32_t n_bytes)
{
  for (uint32_t i = 0; i < n_bytes >> 1; i++)
  {
    inference.buffer[inference.buf_count++] = capture_buf[i];
    if (inference.buf_count >= inference.n_samples)
    {
      inference.buf_count = 0;
      inference.buf_ready = 1;
    }
  }
}

// FreeRTOS capture task
static void capture_task(void *arg)
{
  const int32_t bytes_to_read = (uint32_t)arg;
  while (record_status)
  {
    size_t got = i2s.readBytes((char *)capture_buf, bytes_to_read);
    if (got > 0)
    {
      for (int x = 0; x < bytes_to_read / 2; x++)
        capture_buf[x] = (int16_t)(capture_buf[x]) * 8;
      if (record_status)
        audio_callback(bytes_to_read);
    }
  }
  vTaskDelete(NULL);
}

// Start inference
static bool inference_start(uint32_t n_samples)
{
  inference.buffer = (int16_t *)malloc(n_samples * sizeof(int16_t));
  if (!inference.buffer)
    return false;

  inference.buf_count = 0;
  inference.n_samples = n_samples;
  inference.buf_ready = 0;

  ei_sleep(100);
  record_status = true;
  xTaskCreate(capture_task, "CaptureTask", 1024 * 32, (void *)CAPTURE_CHUNK, 10, NULL);
  return true;
}

// Block until 1-second window is ready
static bool inference_record()
{
  while (inference.buf_ready == 0)
    delay(10);
  inference.buf_ready = 0;
  return true;
}

// Stop capture and free buffer
static void inference_end()
{
  record_status = false;
  ei_free(inference.buffer);
}

// EI signal callback
static int get_audio_signal_data(size_t offset, size_t length, float *out_ptr)
{
  numpy::int16_to_float(inference.buffer + offset, out_ptr, length);
  return EIDSP_OK;
}

// Voice colour challenge
struct VoiceResult
{
  bool ok;
  String label;
  float conf;
};

VoiceResult verifyColor(int randomIndex)
{
  VoiceResult r{false, String(""), 0.0f};
  String randomColor = COLOURS[randomIndex - 1];
  Serial.print("Please say the color: ");
  Serial.println(randomIndex);

  if (!inference_start(EI_CLASSIFIER_RAW_SAMPLE_COUNT))
  {
    Serial.println("[ERROR] Could not allocate audio buffer.");
    return r;
  }

  for (int attempt = 0; attempt < VOICE_ATTEMPTS; attempt++)
  {
    showVoiceAttempt(attempt + 1, VOICE_ATTEMPTS);
    inference_record();

    signal_t signal;
    signal.total_length = EI_CLASSIFIER_RAW_SAMPLE_COUNT;
    signal.get_data = &get_audio_signal_data;

    ei_impulse_result_t result = {};
    EI_IMPULSE_ERROR err = run_classifier(&signal, &result, false);

    if (err != EI_IMPULSE_OK)
    {
      Serial.printf("[ERROR] run_classifier() returned %d\n", err);
      continue;
    }

    float best_val = 0.0f;
    uint8_t best_idx = 0;
    for (uint16_t i = 0; i < EI_CLASSIFIER_LABEL_COUNT; i++)
    {
      if (result.classification[i].value > best_val)
      {
        best_val = result.classification[i].value;
        best_idx = i;
      }
    }

    String detectedLabel = String(result.classification[best_idx].label);
    Serial.printf("Attempt %d: %s (%.1f%%)\n", attempt + 1,
                  result.classification[best_idx].label, best_val * 100.0f);

    r.label = detectedLabel;
    r.conf = best_val;

    if (best_val >= CONFIDENCE_THRESHOLD && detectedLabel.equalsIgnoreCase(randomColor))
    {
      r.ok = true;
      inference_end();
      Serial.println("Color verified!");
      return r;
    }
  }

  inference_end();
  Serial.println("Color verification failed.");
  return r;
}

// Setup
void setup()
{
  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 2000)
    delay(10);

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  // I2C bus + OLED
  Wire.begin();
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR))
  {
    Serial.println("[FATAL] SSD1306 init failed.");
    while (true)
      delay(1000);
  }
  display.clearDisplay();
  displayBanner("Booting...");

  // RTC (PCF8563 on the expansion board)
  if (rtc.begin())
  {
    rtcOK = true;
    rtc.start();
    DateTime now = rtc.now();
    if (now.year() < 2024)
    {
      rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
      Serial.println("[INFO] RTC set from build time.");
    }
  }
  else
  {
    Serial.println("[WARN] PCF8563 not found, falling back to uptime.");
  }

  // SD card
  Serial.print("Initializing SD card...");
  if (!SD.begin(SD_CS_PIN))
  {
    displayBanner("SD INIT FAILED");
    Serial.println("initialization failed!");
    while (true)
      delay(1000);
  }
  Serial.println("ok.");
  bool wrote = writeToSD(CFG_FILE, "CODE:1234");
  Serial.printf("[DEBUG] writeToSD returned %d\n", (int)wrote);

  // Read back lock_config.txt as hex so we can see exactly what is on disk
  {
    File32 vf = SD.open(CFG_FILE);
    if (!vf)
    {
      Serial.println("[DEBUG] verify open FAILED");
    }
    else
    {
      Serial.printf("[DEBUG] verify size=%lu bytes:", (unsigned long)vf.size());
      while (vf.available())
      {
        int b = vf.read();
        Serial.printf(" %02X", b & 0xFF);
      }
      Serial.println();
      vf.close();
    }
  }

  clearLog();

  IrReceiver.begin(IR_RECEIVE_PIN, DISABLE_LED_FEEDBACK);

  if (!i2s_init())
  {
    displayBanner("MIC INIT FAILED");
    Serial.println("[FATAL] PDM init failed — halting.");
    while (true)
      delay(1000);
  }

  randomSeed(esp_random());
  Serial.println("Ready.");
}

void loop()
{
  showLocked();
  Serial.println("Enter 4-digit code:");

  String enteredCode = getEnteredCode();
  String correctCode = readFromSD(CFG_FILE);

  Serial.printf("[DEBUG] entered='%s' (len %u)  stored='%s' (len %u)\n",
                enteredCode.c_str(), (unsigned)enteredCode.length(),
                correctCode.c_str(), (unsigned)correctCode.length());

  if (enteredCode != correctCode)
  {
    appendLog("CODE", "FAIL", enteredCode);
    showResult(false);
    buzzFail();
    Serial.println("Incorrect code. Access denied.");
    delay(2000);
    return;
  }

  appendLog("CODE", "PASS", enteredCode);

  int idx = random(1, 8);
  showVoicePrompt(idx);
  Serial.println("Code correct. Speak the color.");

  VoiceResult vr = verifyColor(idx);
  char detail[40];
  snprintf(detail, sizeof(detail), "%s %.2f", vr.label.c_str(), vr.conf);

  if (vr.ok)
  {
    appendLog("VOICE", "PASS", String(detail));
    showResult(true);
    buzzSuccess();
    Serial.println("=== UNLOCKED ===");
  }
  else
  {
    appendLog("VOICE", "FAIL", String(detail));
    showResult(false);
    buzzFail();
    Serial.println("Voice verification failed. Access denied.");
  }
  delay(2000);
}
