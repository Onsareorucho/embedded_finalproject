#include <Arduino.h>
#include <SPI.h>
#include <SdFat.h>
#include <IRremote.h>
#include <ESP_I2S.h>
#include <or.onsare-project-1_inferencing.h>

/* ── Pin definitions ───────────────────────────────────────────────────── */
#define SD_CS_PIN 21
#define IR_RECEIVE_PIN A0 // A0 on XIAO ESP32S3 — A0 is undefined by the inferencing header
#define PDM_CLK_PIN 42
#define PDM_DATA_PIN 41

/* ── Audio parameters ──────────────────────────────────────────────────── */
#define SAMPLE_RATE EI_CLASSIFIER_FREQUENCY
#define SAMPLE_COUNT EI_CLASSIFIER_RAW_SAMPLE_COUNT
#define WARMUP_MS 30
#define CAPTURE_CHUNK 2048
#define CONFIDENCE_THRESHOLD 0.8f

/* ── Inference buffer ──────────────────────────────────────────────────── */
typedef struct
{
  int16_t *buffer;
  uint8_t buf_ready;
  uint32_t buf_count;
  uint32_t n_samples;
} inference_t;

/* ── Globals ───────────────────────────────────────────────────────────── */
SdFat SD;
File32 myFile;

static I2SClass i2s;
static inference_t inference;
static int16_t capture_buf[CAPTURE_CHUNK];
static bool record_status = false;

/* ── Forward declarations ──────────────────────────────────────────────── */
static bool i2s_init();
static bool inference_start(uint32_t n_samples);
static void inference_end();
static bool inference_record();
static void capture_task(void *arg);
static void audio_callback(uint32_t n_bytes);
static int get_audio_signal_data(size_t offset, size_t length, float *out_ptr);

/* ── SD helpers ────────────────────────────────────────────────────────── */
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

/* ── IR input ──────────────────────────────────────────────────────────── */
String getEnteredCode()
{
  char numArr[10] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  int hexArr[] = {0x16, 0x0C, 0x18, 0x5E, 0x08, 0x1C, 0x5A, 0x42, 0x52, 0x4A};
  String code = "";

  while (code.length() < 4)
  {
    if (IrReceiver.decode())
    {
      if (IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT)
      {
        IrReceiver.resume();
        continue;
      }

      for (int i = 0; i < 10; i++)
      {
        if (IrReceiver.decodedIRData.command == hexArr[i])
        {
          code += numArr[i];
          Serial.print("Received: ");
          Serial.println(numArr[i]);
          IrReceiver.resume();
          delay(1000);
          break;
        }
      }
    }
  }
  return code;
}

/* ── PDM initialisation ────────────────────────────────────────────────── */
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

/* ── Fill inference buffer ─────────────────────────────────────────────── */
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

/* ── FreeRTOS capture task ─────────────────────────────────────────────── */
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

/* ── Start inference ───────────────────────────────────────────────────── */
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

/* ── Block until 1-second window is ready ─────────────────────────────── */
static bool inference_record()
{
  while (inference.buf_ready == 0)
    delay(10);
  inference.buf_ready = 0;
  return true;
}

/* ── Stop capture and free buffer ──────────────────────────────────────── */
static void inference_end()
{
  record_status = false;
  ei_free(inference.buffer);
}

/* ── EI signal callback ────────────────────────────────────────────────── */
static int get_audio_signal_data(size_t offset, size_t length, float *out_ptr)
{
  numpy::int16_to_float(inference.buffer + offset, out_ptr, length);
  return EIDSP_OK;
}

/* ── Voice colour challenge ────────────────────────────────────────────── */
bool verifyColor()
{
  String colorArr[7] = {"Blue", "Cyan", "Green", "Magenta", "Red", "White", "Yellow"};

  int randomIndex = random(1, 8);
  String randomColor = colorArr[randomIndex - 1];
  Serial.print("Please say the color: ");
  Serial.println(randomIndex);

  if (!inference_start(EI_CLASSIFIER_RAW_SAMPLE_COUNT))
  {
    Serial.println("[ERROR] Could not allocate audio buffer.");
    return false;
  }

  for (int attempt = 0; attempt < 4; attempt++)
  {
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

    if (best_val >= CONFIDENCE_THRESHOLD && detectedLabel.equalsIgnoreCase(randomColor))
    {
      inference_end();
      Serial.println("Color verified!");
      return true;
    }
  }

  inference_end();
  Serial.println("Color verification failed.");
  return false;
}

/* ── Setup ─────────────────────────────────────────────────────────────── */
void setup()
{
  Serial.begin(115200);
  while (!Serial.available())
    delay(10);
  Serial.read();

  Serial.print("Initializing SD card...");
  if (!SD.begin(SD_CS_PIN))
  {
    Serial.println("initialization failed!");
    return;
  }
  Serial.println("initialization done.");
  writeToSD("lock_config.txt", "CODE:1234");

  IrReceiver.begin(IR_RECEIVE_PIN, ENABLE_LED_FEEDBACK);

  if (!i2s_init())
  {
    Serial.println("[FATAL] PDM init failed — halting.");
    while (true)
      delay(1000);
  }

  Serial.println("Ready.");
}

/* ── Loop ──────────────────────────────────────────────────────────────── */
void loop()
{
  Serial.println("Enter 4-digit code:");
  String enteredCode = getEnteredCode();
  String correctCode = readFromSD("lock_config.txt");

  if (enteredCode == correctCode)
  {
    Serial.println("Code correct. Speak the color.");
    if (verifyColor())
    {
      Serial.println("=== UNLOCKED ===");
    }
    else
    {
      Serial.println("Voice verification failed. Access denied.");
    }
  }
  else
  {
    Serial.println("Incorrect code. Access denied.");
  }
}
