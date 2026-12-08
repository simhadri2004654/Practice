
#include <Arduino.h>
#include <Wire.h>
#include <SoftwareSerial.h>

#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#include <IRremoteESP8266.h>
#include <IRsend.h>

// ==========================================
// OLED CONFIGURATION
// ==========================================

#define OLED_WIDTH   128
#define OLED_HEIGHT  64
#define OLED_ADDRESS 0x3C

#define OLED_SDA D3
#define OLED_SCL D6

Adafruit_SSD1306 oled(
    OLED_WIDTH,
    OLED_HEIGHT,
    &Wire,
    -1
);

bool oledReady = false;

// ==========================================
// RYLR998 CONFIGURATION
// ==========================================

#define LORA_RX D7
#define LORA_TX D5

#define MY_ADDRESS       2
#define EXPECTED_SENDER  1
#define NETWORK_ID       6

SoftwareSerial loraSerial(LORA_RX, LORA_TX);

uint32_t detectedBaud = 0;

// ==========================================
// ADAFRUIT IR CONFIGURATION
// ==========================================

#define IR_TX_PIN D2
#define IR_RX_PIN D1

#define IR_BITS   28
#define IR_REPEAT 0

IRsend irsend(IR_TX_PIN, false, true);

// ==========================================
// ONBOARD LED CONFIGURATION
// ==========================================

#define IR_ACTIVITY_LED D4
#define RUN_LED_PIN D0

// Both LEDs assumed active LOW

#define LED_ON  LOW
#define LED_OFF HIGH

unsigned long previousBlinkTime = 0;

bool runLedState = false;

#define RUN_BLINK_INTERVAL 500

// ==========================================
// OLED STATUS VARIABLES
// ==========================================

String oledRFStatus = "WAITING";
String oledCommand  = "--";
String oledIRStatus = "IDLE";

// ==========================================
// AC LG2 HEX CODES
// ==========================================

const uint32_t powerOnCode  = 0x880190A;
const uint32_t powerOffCode = 0x88C0051;

const uint32_t coolCode = 0x8808350;
const uint32_t dryCode  = 0x8809902;
const uint32_t fanCode  = 0x880A903;

// FAN SPEED CODES

const uint32_t fanCodes[] =
{
    0x880A903,
    0x880A99C,
    0x880A925,
    0x880A9AD,
    0x880A947,
    0x880A958
};

// TEMPERATURE CODES: 16 TO 30 C

const uint32_t temperatureCodes[] =
{
    0x880815E,
    0x880825F,
    0x8808350,
    0x8808451,
    0x8808552,
    0x8808653,
    0x8808754,
    0x8808855,
    0x8808956,
    0x8808A57,
    0x8808B58,
    0x8808C59,
    0x8808D5A,
    0x8808E5B,
    0x8808F5C
};

// SPECIAL FUNCTIONS

const uint32_t comfortAirCode = 0x881309D;
const uint32_t lightOffCode   = 0x88C00A6;
const uint32_t roomTempCode   = 0x88C0CE6;
const uint32_t viraatCode     = 0x88100DE;

// Initial assumed AC setpoint

uint8_t currentTemperature = 24;

// ==========================================
// GLOBAL VARIABLES
// ==========================================

String rxLine = "";

bool receiverReady = false;

// ==========================================
// OLED DISPLAY
// ONLY RF STATUS, CMD, IR STATUS
// ==========================================

void updateOLED()
{
    if (!oledReady)
        return;

    oled.clearDisplay();

    oled.setTextSize(1);
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextWrap(false);

    // Header

    oled.setCursor(0, 0);
    oled.println("AC CONTROLLER");

    oled.drawFastHLine(0, 12, 128, SSD1306_WHITE);

    // RF STATUS

    oled.setCursor(0, 20);
    oled.print("RF: ");
    oled.println(oledRFStatus);

    // RECEIVED COMMAND

    oled.setCursor(0, 35);
    oled.print("CMD: ");
    oled.println(oledCommand);

    // IR STATUS

    oled.setCursor(0, 50);
    oled.print("IR: ");
    oled.println(oledIRStatus);

    oled.display();
}

// ==========================================
// OLED INITIAL SCREEN
// ==========================================

void showOLEDWaiting()
{
    oledRFStatus = "WAITING";
    oledCommand  = "--";
    oledIRStatus = "IDLE";

    updateOLED();
}

// ==========================================
// PROGRAM RUNNING LED
// ==========================================

void updateRunLED()
{
    if (millis() - previousBlinkTime >= RUN_BLINK_INTERVAL)
    {
        previousBlinkTime = millis();

        runLedState = !runLedState;

        digitalWrite(
            RUN_LED_PIN,
            runLedState ? LED_ON : LED_OFF
        );
    }
}

// ==========================================
// IR ACTIVITY LED
// ==========================================

void irActivityOn()
{
    digitalWrite(IR_ACTIVITY_LED, LED_ON);
}

void irActivityOff()
{
    digitalWrite(IR_ACTIVITY_LED, LED_OFF);
}

// ==========================================
// SERIAL DEBUG OUTPUT
// ==========================================

bool getLoRaResponse(
    String &response,
    unsigned long timeout = 2500
)
{
    String line = "";

    unsigned long startTime = millis();

    while (millis() - startTime < timeout)
    {
        while (loraSerial.available())
        {
            char c = loraSerial.read();

            if (c == '\r')
                continue;

            if (c == '\n')
            {
                line.trim();

                if (line.length() > 0)
                {
                    Serial.print("[AT RX] ");
                    Serial.println(line);

                    response = line;

                    if (line == "+OK")
                        return true;

                    if (line.startsWith("+ERR="))
                        return false;

                    line = "";
                }
            }
            else if (line.length() < 100)
            {
                line += c;
            }
        }

        yield();
    }

    Serial.println("[ERROR] LoRa response timeout");

    return false;
}

// ==========================================
// SEND AT COMMAND
// ==========================================

bool sendAT(const char *command)
{
    while (loraSerial.available())
        loraSerial.read();

    Serial.print("[AT TX] ");
    Serial.println(command);

    loraSerial.print(command);
    loraSerial.print("\r\n");

    String response = "";

    return getLoRaResponse(response);
}

// ==========================================
// AUTOMATIC UART BAUD DETECTION
// ==========================================

bool detectLoRaBaud()
{
    const uint32_t baudRates[] =
    {
        9600,
        115200
    };

    for (uint8_t i = 0; i < 2; i++)
    {
        loraSerial.end();

        delay(200);

        loraSerial.begin(baudRates[i]);

        delay(300);

        while (loraSerial.available())
            loraSerial.read();

        Serial.println();
        Serial.print("[BAUD TEST] ");
        Serial.println(baudRates[i]);

        if (sendAT("AT"))
        {
            detectedBaud = baudRates[i];

            Serial.print("[BAUD FOUND] ");
            Serial.println(detectedBaud);

            return true;
        }
    }

    Serial.println("[ERROR] RYLR998 NOT DETECTED");

    return false;
}

// ==========================================
// CONFIGURE RECEIVER MODULE
// ==========================================

bool configureReceiver()
{
    char command[40];

    Serial.println();
    Serial.println("========== LORA CONFIGURATION ==========");

    snprintf(
        command,
        sizeof(command),
        "AT+ADDRESS=%u",
        MY_ADDRESS
    );

    if (!sendAT(command))
        return false;

    snprintf(
        command,
        sizeof(command),
        "AT+NETWORKID=%u",
        NETWORK_ID
    );

    if (!sendAT(command))
        return false;

    if (!sendAT("AT+PARAMETER=9,7,1,12"))
        return false;

    if (!sendAT("AT+MODE=0"))
        return false;

    Serial.println("[LORA] Configuration successful");

    return true;
}

// ==========================================
// VALIDATE MESSAGE ID
// ==========================================

bool validMessageID(String id)
{
    if (id.length() == 0)
        return false;

    for (uint16_t i = 0; i < id.length(); i++)
    {
        if (!isDigit(id[i]))
            return false;
    }

    return true;
}

// ==========================================
// CONVERT COMMAND TO LG2 HEX CODE
// ==========================================

bool getACCode(String command, uint32_t &code)
{
    command.trim();
    command.toUpperCase();

    // POWER

    if (command == "POWER_ON")
        code = powerOnCode;

    else if (command == "POWER_OFF")
        code = powerOffCode;

    // MODE

    else if (command == "COOL")
        code = coolCode;

    else if (command == "DRY")
        code = dryCode;

    else if (command == "FAN")
        code = fanCode;

    // FAN SPEED

    else if (command == "FAN_1")
        code = fanCodes[0];

    else if (command == "FAN_2")
        code = fanCodes[1];

    else if (command == "FAN_3")
        code = fanCodes[2];

    else if (command == "FAN_4")
        code = fanCodes[3];

    else if (command == "FAN_5")
        code = fanCodes[4];

    else if (command == "FAN_AUTO")
        code = fanCodes[5];

    // TEMPERATURE UP

    else if (command == "TEMP_UP")
    {
        if (currentTemperature >= 30)
        {
            Serial.println("[ERROR] Maximum temperature reached");
            return false;
        }

        currentTemperature++;

        code = temperatureCodes[currentTemperature - 16];
    }

    // TEMPERATURE DOWN

    else if (command == "TEMP_DOWN")
    {
        if (currentTemperature <= 16)
        {
            Serial.println("[ERROR] Minimum temperature reached");
            return false;
        }

        currentTemperature--;

        code = temperatureCodes[currentTemperature - 16];
    }

    // SPECIAL FUNCTIONS

    else if (command == "COMFORT_AIR")
        code = comfortAirCode;

    else if (command == "LIGHT_OFF")
        code = lightOffCode;

    else if (command == "ROOM_TEMP")
        code = roomTempCode;

    else if (command == "VIRAAT" ||
             command == "VIRAAT_DIET")
        code = viraatCode;

    else
        return false;

    return true;
}

// ==========================================
// TRANSMIT IR SIGNAL
// ==========================================

void transmitIR(uint32_t code)
{
    Serial.println();
    Serial.println("========== IR TRANSMISSION ==========");

    Serial.print("[IR HEX] 0x");
    Serial.println(code, HEX);

    Serial.println("[IR PROTOCOL] LG2");
    Serial.println("[IR BITS] 28");
    Serial.println("[IR CARRIER] 38 kHz");

    Serial.println("[IR TX START]");

    // OLED status: transmitting

    oledIRStatus = "TRANSMITTING";
    updateOLED();

    // Onboard IR activity LED ON

    irActivityOn();

    // Send LG2 infrared command

    irsend.sendLG2(code, IR_BITS, IR_REPEAT);

    // Keep indicator ON briefly

    delay(100);

    // Onboard IR activity LED OFF

    irActivityOff();

    Serial.println("[IR TX SUCCESS]");
    Serial.println("[IR TRANSMISSION COMPLETED]");

    // OLED status: transmission completed

    oledIRStatus = "TX DONE";
    updateOLED();

    Serial.println("=====================================");
}

// ==========================================
// PROCESS AC COMMAND
// ==========================================

void processACCommand(String command)
{
    uint32_t irCode = 0;

    command.trim();
    command.toUpperCase();

    oledCommand = command;
    oledIRStatus = "PROCESSING";

    updateOLED();

    Serial.print("[AC COMMAND] ");
    Serial.println(command);

    if (!getACCode(command, irCode))
    {
        oledIRStatus = "NOT SENT";

        updateOLED();

        Serial.println("[ERROR] Unknown AC command");

        return;
    }

    Serial.print("[HEX CODE] 0x");
    Serial.println(irCode, HEX);

    transmitIR(irCode);
}

// ==========================================
// PROCESS RECEIVED RF PACKET
// ==========================================

void processRFPacket(String packet)
{
    packet.trim();

    if (!packet.startsWith("+RCV="))
    {
        Serial.print("[LORA MODULE] ");
        Serial.println(packet);

        return;
    }

    Serial.println();
    Serial.println("========== RF PACKET ==========");

    Serial.println("[RAW RX] " + packet);

    // +RCV=sender,length,payload,RSSI,SNR

    int comma1 = packet.indexOf(',', 5);

    if (comma1 < 0)
        return;

    int comma2 = packet.indexOf(',', comma1 + 1);

    if (comma2 < 0)
        return;

    int comma3 = packet.indexOf(',', comma2 + 1);

    if (comma3 < 0)
        return;

    int comma4 = packet.indexOf(',', comma3 + 1);

    if (comma4 < 0)
        return;

    // Extract fields

    String senderText =
        packet.substring(5, comma1);

    String lengthText =
        packet.substring(comma1 + 1, comma2);

    String payload =
        packet.substring(comma2 + 1, comma3);

    String rssi =
        packet.substring(comma3 + 1, comma4);

    String snr =
        packet.substring(comma4 + 1);

    senderText.trim();
    lengthText.trim();
    payload.trim();
    rssi.trim();
    snr.trim();

    uint16_t sender = senderText.toInt();

    uint16_t payloadLength = lengthText.toInt();

    Serial.print("[SENDER] ");
    Serial.println(sender);

    Serial.print("[PAYLOAD LENGTH] ");
    Serial.println(payloadLength);

    Serial.print("[PAYLOAD] ");
    Serial.println(payload);

    Serial.print("[RSSI] ");
    Serial.println(rssi);

    Serial.print("[SNR] ");
    Serial.println(snr);

    // Validate sender

    if (sender != EXPECTED_SENDER)
    {
        oledRFStatus = "REJECTED";
        oledCommand = "--";
        oledIRStatus = "NOT SENT";

        updateOLED();

        Serial.println("[ERROR] Wrong sender");

        return;
    }

    // Validate payload length

    if (payload.length() != payloadLength)
    {
        oledRFStatus = "INVALID";
        oledCommand = "--";
        oledIRStatus = "NOT SENT";

        updateOLED();

        Serial.println("[ERROR] Payload length mismatch");

        return;
    }

    // Accept two formats:
    // POWER_ON
    // 1:POWER_ON

    String command = payload;

    int separator = payload.indexOf(':');

    if (separator >= 0)
    {
        String messageID =
            payload.substring(0, separator);

        command =
            payload.substring(separator + 1);

        messageID.trim();

        if (!validMessageID(messageID))
        {
            oledRFStatus = "INVALID";
            oledCommand = "--";
            oledIRStatus = "NOT SENT";

            updateOLED();

            Serial.println("[ERROR] Invalid message ID");

            return;
        }

        Serial.print("[MESSAGE ID] ");
        Serial.println(messageID);
    }

    command.trim();
    command.toUpperCase();

    // RF reception confirmed

    oledRFStatus = "RECEIVED";
    oledCommand = command;
    oledIRStatus = "PROCESSING";

    updateOLED();

    Serial.println("[SUCCESS] RF COMMAND RECEIVED");

    Serial.print("[AC COMMAND] ");
    Serial.println(command);

    // Convert command and transmit IR

    processACCommand(command);

    Serial.println("[PROCESS COMPLETE]");
    Serial.println("===============================");
}

// ==========================================
// READ LORA DATA
// ==========================================

void readLoRaData()
{
    while (loraSerial.available())
    {
        char c = loraSerial.read();

        if (c == '\r')
            continue;

        if (c == '\n')
        {
            if (rxLine.length() > 0)
            {
                processRFPacket(rxLine);

                rxLine = "";
            }
        }
        else if (rxLine.length() < 250)
        {
            rxLine += c;
        }
        else
        {
            rxLine = "";

            Serial.println("[ERROR] RF buffer overflow");
        }
    }
}

// ==========================================
// SETUP
// ==========================================

void setup()
{
    Serial.begin(115200);

    delay(500);

    // Initialize I2C OLED

    Wire.begin(OLED_SDA, OLED_SCL);

    Wire.setClock(100000);

    if (oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS))
    {
        oledReady = true;

        Serial.println("[OLED] Initialized");

        showOLEDWaiting();
    }
    else
    {
        Serial.println("[OLED ERROR] Check SDA/SCL/address");
    }

    // Initialize onboard LEDs

    pinMode(IR_ACTIVITY_LED, OUTPUT);

    digitalWrite(IR_ACTIVITY_LED, LED_OFF);

    pinMode(RUN_LED_PIN, OUTPUT);

    digitalWrite(RUN_LED_PIN, LED_OFF);

    // Initialize IR transmitter

    irsend.begin();

    Serial.println("[IR] Transmitter initialized");

    // Detect LoRa UART baud

    if (!detectLoRaBaud())
    {
        Serial.println("[ERROR] RYLR998 NOT DETECTED");

        oledRFStatus = "LORA ERROR";
        oledCommand = "--";
        oledIRStatus = "IDLE";

        updateOLED();

        return;
    }

    // Configure LoRa receiver

    if (!configureReceiver())
    {
        Serial.println("[ERROR] LoRa configuration failed");

        oledRFStatus = "CONFIG ERROR";
        oledCommand = "--";
        oledIRStatus = "IDLE";

        updateOLED();

        return;
    }

    receiverReady = true;

    Serial.println();
    Serial.println("==================================");
    Serial.println("AC RF TO IR RECEIVER READY");
    Serial.println("ADDRESS: 2");
    Serial.println("EXPECTED SENDER: 1");
    Serial.println("NETWORK ID: 6");

    Serial.print("UART BAUD: ");
    Serial.println(detectedBaud);

    Serial.println("WAITING FOR RF COMMANDS");
    Serial.println("==================================");

    showOLEDWaiting();
}

// ==========================================
// MAIN LOOP
// ==========================================

void loop()
{
    // Program heartbeat LED

    updateRunLED();

    if (!receiverReady)
        return;

    // Read incoming RF packets

    readLoRaData();

    yield();
}
