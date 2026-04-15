/*******************************************************************************
 * PS IIDX BLE Controller for ULTIMATE MOBILE 
 *
 * PS IIDX controller -> ESP32-C3 -> IIDX ULTIMATE MOBILE (BLE)
 *
 * Required libraries:
 *   - PsxNewLib        (by SukkoPera)
 *   - NimBLE-Arduino v2.x (by h2zero)
 *
 * Button mapping:
 *   B1 (white key 1)  = PSB_SQUARE
 *   B2 (black key 1)  = PSB_L1
 *   B3 (white key 2)  = PSB_CROSS
 *   B4 (black key 2)  = PSB_R1
 *   B5 (white key 3)  = PSB_CIRCLE
 *   B6 (black key 3)  = PSB_L2
 *   B7 (white key 4)  = PSB_PAD_LEFT
 *   Scratch CW        = PSB_PAD_UP
 *   Scratch CCW       = PSB_PAD_DOWN
 *   START             = PSB_START
 *   SELECT (VEFX)     = PSB_SELECT
 *******************************************************************************/

#include <PsxControllerBitBang.h>
#include <NimBLEDevice.h>

#if defined(AVR)
#include <avr/pgmspace.h>
#else
#include <pgmspace.h>
#endif

// ============================================================
// Pin assignments
// ============================================================
const byte PIN_PS2_ATT = 5;
const byte PIN_PS2_CMD = 10;
const byte PIN_PS2_DAT = 9;
const byte PIN_PS2_CLK = 8;

const byte BUTTON_PIN = 3;  // Sleep button
const byte LED_PIN    = 4;  // Status LED

// ============================================================
// Configuration
// ============================================================

// BLE
static const char* DEVICE_NAME  = "IIDX Entry model";
static const char* SERVICE_UUID = "0000FF00-0000-1000-8000-00805F9B34FB";
static const char* CHAR_UUID    = "0000FF01-0000-1000-8000-00805F9B34FB";

// Poll PS2 faster than BLE notify to avoid missing short encoder pulses
static const uint32_t PS2_POLL_INTERVAL_MS  = 2;

// BLE notify rate (~120 Hz)
static const uint32_t NOTIFY_INTERVAL_MS    = 8;

// Hold duration (ms) for the sleep button to trigger deep sleep
static const uint32_t SLEEP_HOLD_MS         = 1000;

// LED blink interval (ms) while BLE is disconnected (normal)
static const uint32_t LED_BLINK_INTERVAL_MS = 500;

// LED blink interval (ms) when battery is low (fast blink)
static const uint32_t LED_BLINK_LOW_BAT_MS  = 100;

// Scratch delta value sent per detected edge (higher = larger rotation per input)
static const uint8_t SCRATCH_STEP = 30;

// Number of BLE notify frames to hold the scratch value after edge detection.
// Keeps the value visible across BLE connection intervals (typically 20-50 ms).
// e.g. 3 frames x 8 ms = 24 ms hold duration.
static const uint8_t SCRATCH_HOLD_FRAMES = 3;

// Battery (A0 reads half of battery voltage via voltage divider)
static const float    VBATT_MAX             = 4.10f;  // Full charge voltage
static const float    VBATT_MIN             = 3.00f;  // Cutoff voltage
static const float    LOW_BATTERY_THRESHOLD = 0.20f;  // 20%: trigger fast blink
static const uint32_t BATTERY_UPDATE_MS     = 10000;  // Update interval (ms)

// ============================================================
// Globals
// ============================================================
PsxControllerBitBang<PIN_PS2_ATT, PIN_PS2_CMD, PIN_PS2_DAT, PIN_PS2_CLK> psx;

NimBLEServer*         pServer             = nullptr;
NimBLECharacteristic* pCharacteristic     = nullptr;
NimBLECharacteristic* pBattCharacteristic = nullptr;

bool haveController  = false;
bool deviceConnected = false;
bool notifyEnabled   = false;

uint8_t counter_ee = 1;  // Starts at 1, increments by 2 each packet
uint8_t counter_ff = 2;  // Starts at 2, increments by 2 each packet

unsigned long sleepPressStart = 0;

float         batteryLevel  = 1.0f;
unsigned long lastBatteryMs = 0;

// ============================================================
// BLE callbacks
// ============================================================

class ServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo) {
        deviceConnected = true;
        notifyEnabled   = false;
        Serial.println("[BLE] Connected. Waiting for subscribe...");
        digitalWrite(LED_PIN, HIGH);  // Solid on while connected
    }

    void onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) {
        deviceConnected = false;
        notifyEnabled   = false;
        Serial.println("[BLE] Disconnected. Restarting advertising...");
        digitalWrite(LED_PIN, LOW);   // Loop will begin blinking
        NimBLEDevice::getAdvertising()->start();
    }
};

class CharacteristicCallbacks : public NimBLECharacteristicCallbacks {
    void onSubscribe(NimBLECharacteristic* pCharacteristic,
                     NimBLEConnInfo& connInfo,
                     uint16_t subValue) {
        if (subValue == 1) {
            notifyEnabled = true;
            Serial.println("[BLE] Notify subscribed. Starting transmission.");
        } else {
            notifyEnabled = false;
            Serial.println("[BLE] Notify unsubscribed.");
        }
    }
};

// ============================================================
// Packet transmission
// ============================================================

/**
 * Send a 10-byte notification packet to IIDX ULTIMATE MOBILE.
 *
 * The packet consists of two identical 5-byte halves, each with a
 * different counter byte (counter_ee / counter_ff):
 *   [scratch][0x00][btn_b<<4 | btn_c][btn_d][counter]
 *
 * @param scratch  Scratch value: SCRATCH_STEP (CW), 256-SCRATCH_STEP (CCW), or 0
 * @param btn_b    B5(bit0)  B6(bit1)  B7(bit2)
 * @param btn_c    B1(bit0)  B2(bit1)  B3(bit2)  B4(bit3)
 * @param btn_d    START(bit0)  SELECT/VEFX(bit1)
 */
void sendPacket(uint8_t scratch, uint8_t btn_b, uint8_t btn_c, uint8_t btn_d) {
    uint8_t packet[10];

    packet[0] = scratch;
    packet[1] = 0x00;
    packet[2] = (btn_b << 4) | (btn_c & 0x0F);
    packet[3] = btn_d & 0x03;
    packet[4] = counter_ee;

    packet[5] = scratch;
    packet[6] = 0x00;
    packet[7] = (btn_b << 4) | (btn_c & 0x0F);
    packet[8] = btn_d & 0x03;
    packet[9] = counter_ff;

    counter_ee += 2;
    counter_ff += 2;

    pCharacteristic->setValue(packet, 10);
    pCharacteristic->notify();
}

// ============================================================
// Battery
// ============================================================

// Returns battery level in [0.0, 1.0], quantised to 5% steps.
// Level is monotonically non-increasing to avoid spurious upward jumps.
// A0 reads half of battery voltage via voltage divider; multiply by 2 to recover Vbatt.
float readBatteryLevel() {
    uint32_t adcSum = 0;
    for (int i = 0; i < 16; i++) {
        adcSum += analogReadMilliVolts(A0);
    }
    float v = 2.0f * adcSum / 16 / 1000.0f;
    v = constrain(v, VBATT_MIN, VBATT_MAX);
    float level = roundf((v - VBATT_MIN) / (VBATT_MAX - VBATT_MIN) / 0.05f) * 0.05f;
    if (level > batteryLevel) level = batteryLevel;  // only allow decreasing
    return level;
}

// ============================================================
// BLE initialization
// refer : https://watiko.net/2020/12/08/playing-beatmania-iidx-um-with-unofficial-controller/
// ============================================================

void setupBLE() {
    Serial.println("[BLE] Initializing...");

    NimBLEDevice::init(DEVICE_NAME);
    NimBLEDevice::setPower(3);

    pServer = NimBLEDevice::createServer();
    pServer->setCallbacks(new ServerCallbacks());

    // Custom IIDX service
    NimBLEService* pService = pServer->createService(SERVICE_UUID);
    pCharacteristic = pService->createCharacteristic(CHAR_UUID, NIMBLE_PROPERTY::NOTIFY);
    pCharacteristic->setCallbacks(new CharacteristicCallbacks());
    pService->start();

    // Standard BLE Battery Service (0x180F)
    NimBLEService* pBattService = pServer->createService(NimBLEUUID((uint16_t)0x180F));
    pBattCharacteristic = pBattService->createCharacteristic(
        NimBLEUUID((uint16_t)0x2A19),
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY
    );
    uint8_t initBatt = 100;
    pBattCharacteristic->setValue(&initBatt, 1);
    pBattService->start();

    NimBLEAdvertising* pAdvertising = NimBLEDevice::getAdvertising();
    pAdvertising->addServiceUUID(SERVICE_UUID);
    pAdvertising->addServiceUUID(NimBLEUUID((uint16_t)0x180F));
    pAdvertising->start();

    Serial.println("[BLE] Advertising as: " + String(DEVICE_NAME));
}

// ============================================================
// PS2 controller connection
// ============================================================

bool tryConnectController() {
    if (!psx.begin()) return false;

    // IIDX controller is digital-only; config mode is not needed
    Serial.println(F("[PS2] Controller detected."));
    delay(300);

    return true;
}

// ============================================================
// Controller state -> BLE packet
// refer : https://watiko.net/2020/12/08/playing-beatmania-iidx-um-with-unofficial-controller/
// ============================================================

// Accepts a pre-latched scratch value from the high-frequency PS2 polling loop.
void sendControllerState(uint8_t scratch) {
    // btn_c: B1-B4 (lower 4 bits)
    uint8_t btn_c = 0;
    if (psx.buttonPressed(PSB_SQUARE))   btn_c |= 0x01;  // B1 white key 1
    if (psx.buttonPressed(PSB_L1))       btn_c |= 0x02;  // B2 black key 1
    if (psx.buttonPressed(PSB_CROSS))    btn_c |= 0x04;  // B3 white key 2
    if (psx.buttonPressed(PSB_R1))       btn_c |= 0x08;  // B4 black key 2

    // btn_b: B5-B7 (lower 3 bits)
    uint8_t btn_b = 0;
    if (psx.buttonPressed(PSB_CIRCLE))   btn_b |= 0x01;  // B5 white key 3
    if (psx.buttonPressed(PSB_L2))       btn_b |= 0x02;  // B6 black key 3
    if (psx.buttonPressed(PSB_PAD_LEFT)) btn_b |= 0x04;  // B7 white key 4

    // btn_d: START / SELECT
    uint8_t btn_d = 0;
    if (psx.buttonPressed(PSB_START))    btn_d |= 0x01;  // E1 START
    if (psx.buttonPressed(PSB_SELECT))   btn_d |= 0x02;  // E2 SELECT (VEFX)

    sendPacket(scratch, btn_b, btn_c, btn_d);
}

// ============================================================
// setup / loop
// ============================================================

void setup() {
    Serial.begin(115200);
    Serial.println("=================================");
    Serial.println(" IIDX BLE Controller Starting");
    Serial.println("=================================");

    pinMode(A0, INPUT);
    pinMode(BUTTON_PIN, INPUT_PULLUP);
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, HIGH);  // LED on at boot; blinks while disconnected

    setupBLE();

    Serial.println("[INFO] Scan for this device in IIDX ULTIMATE MOBILE.");
    delay(2000);
}

void loop() {
    unsigned long now = millis();

    // --- Sleep button: hold for SLEEP_HOLD_MS to enter deep sleep ---
    if (digitalRead(BUTTON_PIN) == LOW) {
        if (sleepPressStart == 0) {
            sleepPressStart = now;
        } else if (now - sleepPressStart >= SLEEP_HOLD_MS) {
            Serial.println(F("[SYS] Entering deep sleep..."));
            delay(500);
            while (digitalRead(BUTTON_PIN) == LOW) delay(10);
            delay(50);
            digitalWrite(LED_PIN, LOW);
            esp_deep_sleep_enable_gpio_wakeup(BIT(BUTTON_PIN), ESP_GPIO_WAKEUP_GPIO_LOW);
            esp_deep_sleep_start();
        }
    } else {
        sleepPressStart = 0;
    }

    // --- Battery level update ---
    if (now - lastBatteryMs >= BATTERY_UPDATE_MS) {
        lastBatteryMs = now;
        batteryLevel  = readBatteryLevel();
        uint8_t battPct = (uint8_t)(batteryLevel * 100.0f);
        pBattCharacteristic->setValue(&battPct, 1);
        if (deviceConnected) pBattCharacteristic->notify();
        Serial.printf("[BAT] %.0f%%\n", batteryLevel * 100.0f);
    }

    // --- LED blink / status ---
    // Low battery (< 20%): fast blink regardless of connection state.
    // Disconnected (battery OK): slow blink.
    // Connected (battery OK): solid on (managed in ServerCallbacks).
    static unsigned long lastLedToggleMs = 0;
    bool lowBattery = (batteryLevel < LOW_BATTERY_THRESHOLD);
    if (lowBattery) {
        if (now - lastLedToggleMs >= LED_BLINK_LOW_BAT_MS) {
            lastLedToggleMs = now;
            digitalWrite(LED_PIN, !digitalRead(LED_PIN));
        }
    } else if (!deviceConnected) {
        if (now - lastLedToggleMs >= LED_BLINK_INTERVAL_MS) {
            lastLedToggleMs = now;
            digitalWrite(LED_PIN, !digitalRead(LED_PIN));
        }
    }

    // --- Wait if BLE not connected or notify not subscribed ---
    if (!deviceConnected || !notifyEnabled) {
        delay(20);
        return;
    }

    // --- PS2 polling (every PS2_POLL_INTERVAL_MS) ---
    //
    // Runs faster than BLE notify to catch short encoder pulses.
    // On a rising edge, latches the scratch value and sets a hold counter.
    // A reverse-direction edge immediately overwrites the latch,
    // preserving direction-change responsiveness.
    static unsigned long lastPS2PollMs = 0;
    static uint8_t latchedScratch     = 0x00;
    static uint8_t scratchHoldCount   = 0;
    static bool    lastUp             = false;
    static bool    lastDown           = false;

    if (now - lastPS2PollMs >= PS2_POLL_INTERVAL_MS) {
        lastPS2PollMs = now;

        if (!haveController) {
            haveController = tryConnectController();
        } else if (psx.read()) {
            bool curUp   = psx.buttonPressed(PSB_PAD_UP);
            bool curDown = psx.buttonPressed(PSB_PAD_DOWN);

            if (curUp && !lastUp) {
                latchedScratch   = SCRATCH_STEP;                   // CW
                scratchHoldCount = SCRATCH_HOLD_FRAMES;
            } else if (curDown && !lastDown) {
                latchedScratch   = (uint8_t)(256 - SCRATCH_STEP);  // CCW
                scratchHoldCount = SCRATCH_HOLD_FRAMES;
            }
            lastUp   = curUp;
            lastDown = curDown;
        } else {
            Serial.println(F("[PS2] Controller disconnected."));
            haveController   = false;
            lastUp           = false;
            lastDown         = false;
            latchedScratch   = 0x00;
            scratchHoldCount = 0;
        }
    }

    // --- BLE notify (every NOTIFY_INTERVAL_MS) ---
    //
    // Sends the latched scratch value with current button state.
    // The hold counter keeps the scratch value alive across BLE connection
    // intervals; it clears to 0x00 once the counter reaches zero.
    static unsigned long lastNotifyMs = 0;

    if (now - lastNotifyMs >= NOTIFY_INTERVAL_MS) {
        lastNotifyMs = now;

        if (!haveController) {
            sendPacket(0x00, 0x00, 0x00, 0x00);
            latchedScratch   = 0x00;
            scratchHoldCount = 0;
        } else {
            sendControllerState(latchedScratch);
            if (scratchHoldCount > 0 && --scratchHoldCount == 0) {
                latchedScratch = 0x00;
            }
        }
    }
}
