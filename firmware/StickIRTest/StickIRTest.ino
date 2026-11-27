#include <M5Unified.h>
#include <driver/rmt_rx.h>
#include <driver/rmt_tx.h>

namespace {
rmt_channel_handle_t receiver = nullptr;
rmt_channel_handle_t transmitter = nullptr;
rmt_encoder_handle_t encoder = nullptr;
QueueHandle_t frames = nullptr;
rmt_symbol_word_t symbols[64];
constexpr uint16_t markUs = 600;
constexpr uint16_t spacesUs[] = {800, 1600, 800, 800, 1600, 1600,
                                 800, 1600, 1600, 1600, 800, 800};
constexpr size_t testPairs = sizeof(spacesUs) / sizeof(spacesUs[0]);
constexpr uint32_t testTimeoutMs = 500;
uint32_t bursts = 0;
uint32_t testStarted = 0;
bool listening = false;
bool transmitterReady = false;
bool selfTestPending = false;

bool onReceive(rmt_channel_handle_t, const rmt_rx_done_event_data_t* event, void*) {
  BaseType_t wake = pdFALSE;
  xQueueSendFromISR(frames, &event->num_symbols, &wake);
  return wake == pdTRUE;
}

void show(const char* message) {
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setCursor(8, 8);
  M5.Display.setTextSize(2);
  M5.Display.println("Infrared test");
  M5.Display.println();
  M5.Display.println(message);
  M5.Display.printf("Bursts: %lu\n", static_cast<unsigned long>(bursts));
}

bool receive() {
  rmt_receive_config_t timing = {};
  // Match the StickS3 receiver example. The hardware glitch filter has a
  // lower ceiling than the shortest valid remote-control pulse.
  timing.signal_range_min_ns = 1000;
  timing.signal_range_max_ns = 20000000;
  const esp_err_t result = rmt_receive(receiver, symbols, sizeof(symbols), &timing);
  if (result != ESP_OK) {
    Serial.printf("IR receive error: %s\n", esp_err_to_name(result));
    char message[22];
    snprintf(message, sizeof(message), "RMT error 0x%X", static_cast<unsigned>(result));
    show(message);
  }
  return result == ESP_OK;
}

esp_err_t configureTransmitter() {
  rmt_tx_channel_config_t config = {};
  config.gpio_num = GPIO_NUM_46;
  config.clk_src = RMT_CLK_SRC_DEFAULT;
  config.resolution_hz = 1000000;
  config.mem_block_symbols = 64;
  config.trans_queue_depth = 1;
  esp_err_t result = rmt_new_tx_channel(&config, &transmitter);
  if (result != ESP_OK) return result;

  rmt_carrier_config_t carrier = {};
  carrier.frequency_hz = 38000;
  carrier.duty_cycle = 0.33f;
  result = rmt_apply_carrier(transmitter, &carrier);
  if (result != ESP_OK) return result;

  rmt_copy_encoder_config_t copy = {};
  result = rmt_new_copy_encoder(&copy, &encoder);
  if (result != ESP_OK) return result;
  return rmt_enable(transmitter);
}

esp_err_t sendTestSignal() {
  // Use a custom pulse pattern with no remote-control command.
  static rmt_symbol_word_t signal[testPairs + 1];
  for (size_t i = 0; i < testPairs; ++i) {
    signal[i].level0 = 1;
    signal[i].duration0 = markUs;
    signal[i].duration1 = spacesUs[i];
  }
  signal[testPairs].level0 = 1;
  signal[testPairs].duration0 = markUs;
  rmt_transmit_config_t config = {};
  return rmt_transmit(transmitter, encoder, signal, sizeof(signal), &config);
}

bool matchesTestSignal(size_t count) {
  // Allow for a leading idle interval and the receiver's pulse distortion.
  size_t matched = 0;
  for (size_t i = 0; i + 1 < count * 2; ++i) {
    const auto& mark = symbols[i / 2];
    const auto& space = symbols[(i + 1) / 2];
    const int markDuration = i % 2 ? mark.duration1 : mark.duration0;
    const int spaceDuration = i % 2 ? space.duration0 : space.duration1;
    if (abs(markDuration - markUs) <= 300 &&
        abs(spaceDuration - spacesUs[matched]) <= 350) {
      if (++matched == testPairs) return true;
      ++i;
    } else {
      matched = 0;
    }
  }
  return false;
}
}  // namespace

void setup() {
  auto config = M5.config();
  config.serial_baudrate = 115200;
  config.internal_spk = false;
  config.internal_mic = false;
  M5.begin(config);
  M5.Speaker.end();
  M5.Display.setRotation(3);
  M5.Display.setTextColor(TFT_WHITE);

  // This proof assumes USB is the only power source and no accessories are attached.
  if (!M5.Power.setExtOutput(true) || !M5.Power.getExtOutput()) {
    show("IR power error");
    return;
  }
  frames = xQueueCreate(1, sizeof(size_t));
  rmt_rx_channel_config_t configRx = {};
  configRx.gpio_num = GPIO_NUM_42;
  configRx.clk_src = RMT_CLK_SRC_DEFAULT;
  configRx.resolution_hz = 1000000;
  configRx.mem_block_symbols = 64;
  rmt_rx_event_callbacks_t callbacks = {};
  callbacks.on_recv_done = onReceive;
  if (!frames || rmt_new_rx_channel(&configRx, &receiver) != ESP_OK ||
      rmt_rx_register_event_callbacks(receiver, &callbacks, nullptr) != ESP_OK ||
      rmt_enable(receiver) != ESP_OK) {
    show("IR setup error");
    return;
  }
  const esp_err_t txResult = configureTransmitter();
  transmitterReady = txResult == ESP_OK;
  if (!transmitterReady) {
    Serial.printf("IR transmitter error: %s\n", esp_err_to_name(txResult));
  }
  show(transmitterReady ? "Press A to test" : "Aim remote here");
  listening = receive();
}

void loop() {
  M5.update();
  size_t count = 0;
  if (listening && xQueueReceive(frames, &count, 0) == pdTRUE) {
    if (selfTestPending && matchesTestSignal(count)) {
      selfTestPending = false;
      show("Self-test seen");
      Serial.printf("IR self-test received: %u pulse pairs\n", static_cast<unsigned>(count));
    } else if (!selfTestPending && count >= 8) {
      ++bursts;
      show("IR burst seen");
      Serial.printf("IR burst %lu: %u pulse pairs\n",
                    static_cast<unsigned long>(bursts), static_cast<unsigned>(count));
    }
    listening = receive();
  }
  if (selfTestPending && millis() - testStarted >= testTimeoutMs) {
    selfTestPending = false;
    show("No test return");
    Serial.println("IR self-test timed out");
  }
  if (listening && transmitterReady && !selfTestPending && M5.BtnA.wasPressed()) {
    const esp_err_t result = sendTestSignal();
    if (result == ESP_OK) {
      selfTestPending = true;
      testStarted = millis();
      show("Testing...");
    } else {
      show("IR send error");
      Serial.printf("IR transmit error: %s\n", esp_err_to_name(result));
    }
  }
  delay(5);
}
