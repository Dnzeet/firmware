#include "custom_ir.h"
#include "TV-B-Gone.h" // for checkIrTxPin(), StartTvBGoneForRegion()
#include "ir_read.h"   // for IrRead::captureOneSignal()
#include "core/display.h"
#include "core/mykeyboard.h"
#include "core/sd_functions.h"
#include "core/settings.h"
#include "core/type_convertion.h"
#include "core/utils.h"
#include "ir_utils.h"
#include <IRutils.h>

uint32_t swap32(uint32_t value) {
    return ((value & 0x000000FF) << 24) | ((value & 0x0000FF00) << 8) | ((value & 0x00FF0000) >> 8) |
           ((value & 0xFF000000) >> 24);
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Custom IR

static std::vector<IRCode *> codes;

void resetCodesArray() {
    for (auto code : codes) { delete code; }
    codes.clear();
}

static std::vector<IRCode *> recent_ircodes;

void addToRecentCodes(IRCode *ircode) {
    // copy ircode -> recent_ircodes
    // if code exist in recent codes do not save it
    for (auto recent_ircode : recent_ircodes) {
        if (recent_ircode->filepath == ircode->filepath) { return; }
    }

    IRCode *ircode_copy = new IRCode(ircode);
    recent_ircodes.insert(recent_ircodes.begin(), ircode_copy);

    if (recent_ircodes.size() > 16) { // cycle
        delete recent_ircodes.back();
        recent_ircodes.pop_back();
    }
}

void selectRecentIrMenu() {
    // show menu with filenames
    checkIrTxPin();
    options = {};
    bool exit = false;
    IRCode *selected_code = NULL;
    for (auto recent_ircode : recent_ircodes) {
        if (recent_ircode->filepath == "") continue; // not inited
        // else
        options.push_back({recent_ircode->filepath.c_str(), [recent_ircode, &selected_code]() {
                               selected_code = recent_ircode;
                           }});
    }
    options.push_back({"Main Menu", [&]() { exit = true; }});

    int idx = 0;
    while (1) {
        idx = loopOptions(options, idx);
        if (selected_code != NULL) {
            sendIRCommand(selected_code);
            selected_code = NULL;
        }
        if (check(EscPress) || exit) break;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    options.clear();

    return;
}

bool txIrFile(FS *fs, const String &filepath, bool hideDefaultUI) {
    // SPAM all codes of the file

    int total_codes = 0;
    String line;

    File databaseFile = fs->open(filepath, FILE_READ);

    setup_ir_pin(bruceConfigPins.irTx, OUTPUT);
    // digitalWrite(bruceConfigPins.irTx, LED_ON);

    if (!databaseFile) {
        Serial.println("Failed to open database file.");
        displayError("Fail to open file");
        delay(2000);
        return false;
    }
    Serial.println("Opened database file.");

    bool endingEarly = false;
    int codes_sent = 0;
    uint16_t frequency = 0;
    String rawData = "";
    String protocol = "";
    String address = "";
    String command = "";
    String value = "";
    uint8_t bits = 32;

    databaseFile.seek(0); // comes back to first position

    // count the number of codes to replay
    while (databaseFile.available()) {
        line = databaseFile.readStringUntil('\n');
        if (line.startsWith("type:")) total_codes++;
    }

    Serial.printf("\nStarted SPAM all codes with: %d codes", total_codes);
    // comes back to first position, beggining of the file
    databaseFile.seek(0);
    while (databaseFile.available()) {
        if (!hideDefaultUI) { progressHandler(codes_sent, total_codes); }
        line = databaseFile.readStringUntil('\n');
        if (line.endsWith("\r")) line.remove(line.length() - 1);

        if (line.startsWith("type:")) {
            codes_sent++;
            String type = line.substring(5);
            type.trim();
            Serial.println("Type: " + type);
            if (type == "raw") {
                Serial.println("RAW code");
                while (databaseFile.available()) {
                    line = databaseFile.readStringUntil('\n');
                    if (line.endsWith("\r")) line.remove(line.length() - 1);

                    if (line.startsWith("frequency:")) {
                        line = line.substring(10);
                        line.trim();
                        frequency = line.toInt();
                        Serial.printf("Frequency: %d\n", frequency);
                    } else if (line.startsWith("data:")) {
                        rawData = line.substring(5);
                        rawData.trim();
                        Serial.println("RawData: " + rawData);
                    } else if ((frequency != 0 && rawData != "") || line.startsWith("#")) {
                        IRCode code;
                        code.type = "raw";
                        code.data = rawData;
                        code.frequency = frequency;
                        sendIRCommand(&code, hideDefaultUI);

                        rawData = "";
                        frequency = 0;
                        type = "";
                        line = "";
                        break;
                    }
                }
            } else if (type == "parsed") {
                Serial.println("PARSED");
                while (databaseFile.available()) {
                    line = databaseFile.readStringUntil('\n');
                    if (line.endsWith("\r")) line.remove(line.length() - 1);

                    if (line.startsWith("protocol:")) {
                        protocol = line.substring(9);
                        protocol.trim();
                        Serial.println("Protocol: " + protocol);
                    } else if (line.startsWith("address:")) {
                        address = line.substring(8);
                        address.trim();
                        Serial.println("Address: " + address);
                    } else if (line.startsWith("command:")) {
                        command = line.substring(8);
                        command.trim();
                        Serial.println("Command: " + command);
                    } else if (line.startsWith("value:") || line.startsWith("state:")) {
                        value = line.substring(6);
                        value.trim();
                        Serial.println("Value: " + value);
                    } else if (line.startsWith("bits:")) {
                        bits = line.substring(strlen("bits:")).toInt();
                        Serial.println("bits: " + bits);
                    } else if (line.indexOf("#") != -1) { // TODO: also detect EOF
                        IRCode code(protocol, address, command, value, bits);
                        sendIRCommand(&code, hideDefaultUI);

                        protocol = "";
                        address = "";
                        command = "";
                        value = "";
                        bits = 32;
                        type = "";
                        line = "";
                        break;
                    }
                }
            }
        }
        // if user is pushing (holding down) TRIGGER button, stop transmission early
        if (check(SelPress)) // Pause TV-B-Gone
        {
            while (check(SelPress)) { vTaskDelay(pdMS_TO_TICKS(1)); }
            if (!hideDefaultUI) { displayTextLine("Paused"); }

            while (!check(SelPress)) { // If Presses Select again, continues
                if (check(EscPress)) {
                    endingEarly = true;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(1));
            }
            while (check(SelPress)) { vTaskDelay(pdMS_TO_TICKS(1)); }
            if (endingEarly) break; // Cancels  custom IR Spam
            if (!hideDefaultUI) { displayTextLine("Running, Wait"); }
        }
    } // end while file has lines to process
    databaseFile.close();
    Serial.println("closed");
    Serial.println("EXTRA finished");

    resetCodesArray();
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
    return true;
}

void otherIRcodes() {
    checkIrTxPin();
    resetCodesArray();
    String filepath;
    FS *fs = NULL;

    returnToMenu = true; // make sure menu is redrawn when quitting in any point

    options = {
        {"Recent",   selectRecentIrMenu       },
        {"LittleFS", [&]() { fs = &LittleFS; }},
        {"Menu",     yield                    },
    };
    if (setupSdCard()) options.insert(options.begin(), {"SD Card", [&]() { fs = &SD; }});

    loopOptions(options);

    if (fs == NULL) { // recent or menu was selected
        return;
    }

    // select a file to tx
    if (!(*fs).exists("/BruceIR")) (*fs).mkdir("/BruceIR");

    // startPath: remember the last visited folder so the user lands back there
    // after pressing back in the command list
    String startPath = "/BruceIR";

    while (true) {
        filepath = loopSD(*fs, true, "IR", startPath);
        if (filepath == "") return; // user cancelled / pressed back at root

        // Remember the folder of the selected file for next loop iteration
        startPath = filepath.substring(0, filepath.lastIndexOf('/'));
        if (startPath == "") startPath = "/";

        // select mode
        bool exit = false;
        bool mode_cmd = true;
        options = {
            {"Choose cmd", [&]() { mode_cmd = true; } },
            {"Spam all",   [&]() { mode_cmd = false; }},
            {"Menu",       [&]() { exit = true; }     },
        };

        loopOptions(options);

        if (exit) return;

        if (!mode_cmd) {
            // Spam all selected
            txIrFile(fs, filepath);
            // After spam, loop back to file picker in the same folder
            continue;
        }

        // Choose cmd:
        // chooseCmdIrFile returns false = short back → loop back to file browser
        //                          true  = long press / Main Menu → exit
        bool goToMain = chooseCmdIrFile(fs, filepath);
        if (goToMain) return;
        // else: loop back to loopSD, starting in the same folder (startPath)
    }
} // end of otherIRcodes

// IR commands

void sendIRCommand(IRCode *code, bool hideDefaultUI) {
    setup_ir_pin(bruceConfigPins.irTx, OUTPUT);
    // https://developer.flipper.net/flipperzero/doxygen/infrared_file_format.html
    if (code->type.equalsIgnoreCase("raw")) sendRawCommand(code->frequency, code->data, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("NEC"))
        sendNECCommand(code->address, code->command, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("NECext"))
        sendNECextCommand(code->address, code->command, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("RC5") || code->protocol.equalsIgnoreCase("RC5X"))
        sendRC5Command(code->address, code->command, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("RC6"))
        sendRC6Command(code->address, code->command, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("Samsung32"))
        sendSamsungCommand(code->address, code->command, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("SIRC"))
        sendSonyCommand(code->address, code->command, 12, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("SIRC15"))
        sendSonyCommand(code->address, code->command, 15, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("SIRC20"))
        sendSonyCommand(code->address, code->command, 20, hideDefaultUI);
    else if (code->protocol.equalsIgnoreCase("Kaseikyo"))
        sendKaseikyoCommand(code->address, code->command, hideDefaultUI);
    // Others protocols of IRRemoteESP8266, not related to Flipper Zero IR File Format
    else if (
        code->protocol != "" && code->data != "" &&
        strToDecodeType(code->protocol.c_str()) != decode_type_t::UNKNOWN
    )
        sendDecodedCommand(code->protocol, code->data, code->bits, hideDefaultUI);
}

void sendNECCommand(String address, String command, bool hideDefaultUI) {
    IRsend irsend(bruceConfigPins.irTx); // Set the GPIO to be used to sending the message.
    irsend.begin();
    if (!hideDefaultUI) { displayTextLine("Sending.."); }
    uint16_t addressValue = strtoul(address.substring(0, 2).c_str(), nullptr, 16);
    uint16_t commandValue = strtoul(command.substring(0, 2).c_str(), nullptr, 16);
    uint64_t data = irsend.encodeNEC(addressValue, commandValue);
    irsend.sendNEC(data, 32);

    if (bruceConfigPins.irTxRepeats > 0) {
        for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) { irsend.sendNEC(data, 32); }
    }

    Serial.println(
        "Sent NEC Command" + (bruceConfigPins.irTxRepeats > 0
                                  ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                  : "")
    );

    digitalWrite(bruceConfigPins.irTx, LED_OFF);
}

void sendNECextCommand(String address, String command, bool hideDefaultUI) {
    IRsend irsend(bruceConfigPins.irTx); // Set the GPIO to be used to sending the message.
    irsend.begin();
    if (!hideDefaultUI) { displayTextLine("Sending.."); }

    int first_zero_byte_pos = address.indexOf("00", 2);
    if (first_zero_byte_pos != -1) address = address.substring(0, first_zero_byte_pos);
    first_zero_byte_pos = command.indexOf("00", 2);
    if (first_zero_byte_pos != -1) command = command.substring(0, first_zero_byte_pos);

    address.replace(" ", "");
    command.replace(" ", "");

    uint16_t addressValue = strtoul(address.c_str(), nullptr, 16);
    uint16_t commandValue = strtoul(command.c_str(), nullptr, 16);

    // Invert Endianness
    uint16_t newAddress = (addressValue >> 8) | (addressValue << 8);
    uint16_t newCommand = (commandValue >> 8) | (commandValue << 8);

    // NEC protocol bit order is LSB first
    uint16_t lsbAddress = reverseBits(newAddress, 16);
    uint16_t lsbCommand = reverseBits(newCommand, 16);

    uint32_t data = ((uint32_t)lsbAddress << 16) | lsbCommand;
    irsend.sendNEC(data, 32); // Sends MSB first

    if (bruceConfigPins.irTxRepeats > 0) {
        for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) { irsend.sendNEC(data, 32); }
    }

    Serial.println(
        "Sent NECext Command" + (bruceConfigPins.irTxRepeats > 0
                                     ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                     : "")
    );
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
}

void sendRC5Command(String address, String command, bool hideDefaultUI) {
    IRsend irsend(bruceConfigPins.irTx, true); // Set the GPIO to be used to sending the message.
    irsend.begin();
    if (!hideDefaultUI) { displayTextLine("Sending.."); }
    uint8_t addressValue = strtoul(address.substring(0, 2).c_str(), nullptr, 16);
    uint8_t commandValue = strtoul(command.substring(0, 2).c_str(), nullptr, 16);
    uint16_t data = irsend.encodeRC5(addressValue, commandValue);
    irsend.sendRC5(data, 13);

    if (bruceConfigPins.irTxRepeats > 0) {
        for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) { irsend.sendRC5(data, 13); }
    }
    Serial.println(
        "Sent RC5 Command" + (bruceConfigPins.irTxRepeats > 0
                                  ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                  : "")
    );
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
}

void sendRC6Command(String address, String command, bool hideDefaultUI) {
    IRsend irsend(bruceConfigPins.irTx, true); // Set the GPIO to be used to sending the message.
    irsend.begin();
    if (!hideDefaultUI) { displayTextLine("Sending.."); }
    address.replace(" ", "");
    command.replace(" ", "");
    uint32_t addressValue = strtoul(address.substring(0, 2).c_str(), nullptr, 16);
    uint32_t commandValue = strtoul(command.substring(0, 2).c_str(), nullptr, 16);
    uint64_t data = irsend.encodeRC6(addressValue, commandValue);

    irsend.sendRC6(data, 20);

    if (bruceConfigPins.irTxRepeats > 0) {
        for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) { irsend.sendRC6(data, 20); }
    }

    Serial.println(
        "Sent RC6 Command" + (bruceConfigPins.irTxRepeats > 0
                                  ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                  : "")
    );
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
}

void sendSamsungCommand(String address, String command, bool hideDefaultUI) {
    IRsend irsend(bruceConfigPins.irTx); // Set the GPIO to be used to sending the message.
    irsend.begin();
    if (!hideDefaultUI) { displayTextLine("Sending.."); }
    uint8_t addressValue = strtoul(address.substring(0, 2).c_str(), nullptr, 16);
    uint8_t commandValue = strtoul(command.substring(0, 2).c_str(), nullptr, 16);
    uint64_t data = irsend.encodeSAMSUNG(addressValue, commandValue);

    irsend.sendSAMSUNG(data, 32);

    if (bruceConfigPins.irTxRepeats > 0) {
        for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) { irsend.sendSAMSUNG(data, 32); }
    }

    Serial.println(
        "Sent Samsung Command" + (bruceConfigPins.irTxRepeats > 0
                                      ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                      : "")
    );
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
}

void sendSonyCommand(String address, String command, uint8_t nbits, bool hideDefaultUI) {
    IRsend irsend(bruceConfigPins.irTx); // Set the GPIO to be used to sending the message.
    irsend.begin();
    if (!hideDefaultUI) { displayTextLine("Sending.."); }

    address.replace(" ", "");
    command.replace(" ", "");

    uint32_t addressValue = strtoul(address.c_str(), nullptr, 16);
    uint32_t commandValue = strtoul(command.c_str(), nullptr, 16);

    uint16_t swappedAddr = static_cast<uint16_t>(swap32(addressValue));
    uint8_t swappedCmd = static_cast<uint8_t>(swap32(commandValue));

    uint32_t data;

    if (nbits == 12) {
        // SIRC (12 bits)
        data = ((swappedAddr & 0x1F) << 7) | (swappedCmd & 0x7F);
    } else if (nbits == 15) {
        // SIRC15 (15 bits)
        data = ((swappedAddr & 0xFF) << 7) | (swappedCmd & 0x7F);
    } else if (nbits == 20) {
        // SIRC20 (20 bits)
        data = ((swappedAddr & 0x1FFF) << 7) | (swappedCmd & 0x7F);
    } else {
        Serial.println("Invalid Sony (SIRC) protocol bit size.");
        return;
    }

    // SIRC protocol bit order is LSB First
    data = reverseBits(data, nbits);

    // 1 initial + 2 repeat
    irsend.sendSony(data, nbits, 2); // Sends MSB First

    if (bruceConfigPins.irTxRepeats > 0) {
        for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) { irsend.sendSony(data, nbits, 2); }
    }

    Serial.println(
        "Sent Sony Command" + (bruceConfigPins.irTxRepeats > 0
                                   ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                   : "")
    );
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
}

void sendKaseikyoCommand(String address, String command, bool hideDefaultUI) {
    IRsend irsend(bruceConfigPins.irTx); // Set the GPIO to be used to sending the message.
    irsend.begin();
    if (!hideDefaultUI) { displayTextLine("Sending.."); }

    address.replace(" ", "");
    command.replace(" ", "");

    uint32_t addressValue = strtoul(address.c_str(), nullptr, 16);
    uint32_t commandValue = strtoul(command.c_str(), nullptr, 16);

    uint32_t newAddress = swap32(addressValue);
    uint16_t newCommand = static_cast<uint16_t>(swap32(commandValue));

    uint8_t id = (newAddress >> 24) & 0xFF;
    uint16_t vendor_id = (newAddress >> 8) & 0xFFFF;
    uint8_t genre1 = (newAddress >> 4) & 0x0F;
    uint8_t genre2 = newAddress & 0x0F;

    uint16_t data = newCommand & 0x3FF;

    byte bytes[6];
    bytes[0] = vendor_id & 0xFF;
    bytes[1] = (vendor_id >> 8) & 0xFF;

    uint8_t vendor_parity = bytes[0] ^ bytes[1];
    vendor_parity = (vendor_parity & 0xF) ^ (vendor_parity >> 4);

    bytes[2] = (genre1 << 4) | (vendor_parity & 0x0F);
    bytes[3] = ((data & 0x0F) << 4) | genre2;
    bytes[4] = ((id & 0x03) << 6) | ((data >> 4) & 0x3F);

    bytes[5] = bytes[2] ^ bytes[3] ^ bytes[4];

    uint64_t lsb_data = 0;
    for (int i = 0; i < 6; i++) { lsb_data |= (uint64_t)bytes[i] << (8 * i); }

    // LSB First --> MSB First
    uint64_t msb_data = reverseBits(lsb_data, 48);

    irsend.sendPanasonic64(msb_data, 48); // Sends MSB First

    if (bruceConfigPins.irTxRepeats > 0) {
        for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) { irsend.sendPanasonic64(msb_data, 48); }
    }

    Serial.println(
        "Sent Kaseikyo Command" + (bruceConfigPins.irTxRepeats > 0
                                       ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                       : "")
    );
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
}

bool sendDecodedCommand(String protocol, String value, uint8_t bits, bool hideDefaultUI) {
    // https://github.com/crankyoldgit/IRremoteESP8266/blob/master/examples/SmartIRRepeater/SmartIRRepeater.ino
#if !defined(LITE_VERSION)
    decode_type_t type = strToDecodeType(protocol.c_str());
    if (type == decode_type_t::UNKNOWN) return false;

    IRsend irsend(bruceConfigPins.irTx); // Set the GPIO to be used to sending the message.
    irsend.begin();
    bool success = false;
    if (!hideDefaultUI) { displayTextLine("Sending.."); }

    if (hasACState(type)) {
        // need to send the state (still passed from value)
        uint8_t state[bits / 8] = {0};
        uint16_t state_pos = 0;
        for (uint16_t i = 0; i < value.length(); i += 3) {
            // parse  value -> state
            uint8_t highNibble = hexCharToDecimal(value[i]);
            uint8_t lowNibble = hexCharToDecimal(value[i + 1]);
            state[state_pos] = (highNibble << 4) | lowNibble;
            state_pos++;
        }
        // success = irsend.send(type, state, bits / 8);
        success = irsend.send(type, state, state_pos); // safer

        if (bruceConfigPins.irTxRepeats > 0) {
            for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) {
                irsend.send(type, state, state_pos);
            }
        }

    } else {
        value.replace(" ", "");
        uint64_t value_int = strtoull(value.c_str(), nullptr, 16);

        success =
            irsend.send(type, value_int, bits); // bool send(const decode_type_t type, const uint64_t data,
                                                // const uint16_t nbits, const uint16_t repeat = kNoRepeat);

        if (bruceConfigPins.irTxRepeats > 0) {
            for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) { irsend.send(type, value_int, bits); }
        }
    }

    delay(20);
    Serial.println(
        "Sent Decoded Command" + (bruceConfigPins.irTxRepeats > 0
                                      ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                      : "")
    );
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
    return success;
#else
    if (!hideDefaultUI) { displayTextLine("Unavailable on this Version"); }
    delay(1000);
    return false;
#endif
}

void sendRawCommand(uint16_t frequency, String rawData, bool hideDefaultUI) {
#ifdef USE_BOOST /// ENABLE 5V OUTPUT
    hal_pmic_enable_otg();
#endif

    IRsend irsend(bruceConfigPins.irTx); // Set the GPIO to be used to sending the message.
    irsend.begin();
    if (!hideDefaultUI) { displayTextLine("Sending.."); }

    uint16_t dataBufferSize = 1;
    for (int i = 0; i < rawData.length(); i++) {
        if (rawData[i] == ' ') dataBufferSize += 1;
    }
    uint16_t *dataBuffer = (uint16_t *)malloc((dataBufferSize) * sizeof(uint16_t));

    uint16_t count = 0;
    // Parse raw data string
    while (rawData.length() > 0 && count < dataBufferSize) {
        int delimiterIndex = rawData.indexOf(' ');
        if (delimiterIndex == -1) { delimiterIndex = rawData.length(); }
        String dataChunk = rawData.substring(0, delimiterIndex);
        rawData.remove(0, delimiterIndex + 1);
        dataBuffer[count++] = (dataChunk.toInt());
    }

    Serial.println("Parsing raw data complete.");
    // Serial.println(count);
    // Serial.println(dataBuffer[count-1]);
    // Serial.println(dataBuffer[0]);

    // Send raw command
    irsend.sendRaw(dataBuffer, count, frequency);

    if (bruceConfigPins.irTxRepeats > 0) {
        for (uint8_t i = 1; i <= bruceConfigPins.irTxRepeats; i++) {
            irsend.sendRaw(dataBuffer, count, frequency);
        }
    }

    free(dataBuffer);

    Serial.println(
        "Sent Raw Command" + (bruceConfigPins.irTxRepeats > 0
                                  ? " (1 initial + " + String(bruceConfigPins.irTxRepeats) + " repeats)"
                                  : "")
    );
    digitalWrite(bruceConfigPins.irTx, LED_OFF);
}

namespace {

// Parses up to 100 commands from an .ir file into the global `codes` vector.
// Returns false if the file could not be opened.
bool parseIrFileToCodes(FS *fs, const String &filepath) {
    resetCodesArray();
    File databaseFile = fs->open(filepath, FILE_READ);
    drawMainBorder();

    if (!databaseFile) {
        Serial.println("Failed to open IR file.");
        return false;
    }
    Serial.println("Opened IR file.");

    int total_codes = 0;
    String line;
    String txt;
    codes.push_back(new IRCode());

    while (databaseFile.available() && total_codes < 100) {
        line = databaseFile.readStringUntil('\n');
        int colonIdx = line.indexOf(':');
        txt = (colonIdx >= 0) ? line.substring(colonIdx + 1) : "";
        txt.trim();

        if (line.startsWith("name:")) {
            if (codes[total_codes]->name != "") {
                total_codes++;
                codes.push_back(new IRCode());
            }
            codes[total_codes]->name = txt;
            codes[total_codes]->filepath = txt + " " + filepath.substring(1 + filepath.lastIndexOf("/"));
        } else if (line.startsWith("type:")) {
            codes[total_codes]->type = txt;
        } else if (line.startsWith("protocol:")) {
            codes[total_codes]->protocol = txt;
        } else if (line.startsWith("address:")) {
            codes[total_codes]->address = txt;
        } else if (line.startsWith("frequency:")) {
            codes[total_codes]->frequency = txt.toInt();
        } else if (line.startsWith("bits:")) {
            codes[total_codes]->bits = txt.toInt();
        } else if (line.startsWith("command:")) {
            codes[total_codes]->command = txt;
        } else if (line.startsWith("data:") || line.startsWith("value:") || line.startsWith("state:")) {
            codes[total_codes]->data = txt;
        } else if (line.startsWith("#") && total_codes < (int)codes.size() && codes[total_codes]->name != "") {
            total_codes++;
            codes.push_back(new IRCode());
        }
    }
    databaseFile.close();
    return true;
}

// Handles short vs long EscPress after loopOptions() returns without running a lambda.
// Returns true if long-press (>= 2s) -> go to main menu; false -> go back one level.
bool checkLongEscToMainMenu() {
    unsigned long pressStart = millis();
    bool longPress = false;
    while (check(EscPress)) {
        if (millis() - pressStart >= 2000) {
            longPress = true;
            break;
        }
        delay(10);
    }
    while (check(EscPress)) delay(10);
    return longPress;
}

} // namespace

bool chooseCmdIrFile(FS *fs, const String &filepath) {
    checkIrTxPin();
    returnToMenu = true;

    if (!parseIrFileToCodes(fs, filepath)) return false;

    setup_ir_pin(bruceConfigPins.irTx, OUTPUT);

    options = {};
    bool exit = false;
    bool goToMainMenu = false;
    bool actionTaken = false;

    for (auto code : codes) {
        if (code->name != "") {
            options.push_back({code->name.c_str(), [code, &actionTaken]() {
                                   actionTaken = true;
                                   sendIRCommand(code);
                                   addToRecentCodes(code);
                               }});
        }
    }
    options.push_back({"Main Menu", [&]() {
                           actionTaken = true;
                           exit = true;
                           goToMainMenu = true;
                       }});

#ifdef USE_BOOST /// DISABLE 5V OUTPUT
    hal_pmic_disable_otg();
#endif

    digitalWrite(bruceConfigPins.irTx, LED_OFF);
    int idx = 0;
    while (1) {
        actionTaken = false;
        idx = loopOptions(options, idx);

        if (exit) break;

        if (!actionTaken) {
            goToMainMenu = checkLongEscToMainMenu();
            break;
        }
    }
    options.clear();
    resetCodesArray();
    delay(100);
    while (check(EscPress)) delay(10);

    if (!goToMainMenu) { returnToMenu = false; }
    return goToMainMenu;
}

int pickCmdIrFile(FS *fs, const String &filepath, IRCode &outCode) {
    checkIrTxPin();
    returnToMenu = true;

    if (!parseIrFileToCodes(fs, filepath)) return 1;

    options = {};
    bool exit = false;
    bool goToMainMenu = false;
    bool actionTaken = false;
    bool picked = false;
    IRCode *selected = nullptr;

    for (auto code : codes) {
        if (code->name != "") {
            options.push_back({code->name.c_str(), [code, &actionTaken, &picked, &selected, &exit]() {
                                   actionTaken = true;
                                   picked = true;
                                   selected = code;
                                   exit = true;
                               }});
        }
    }
    options.push_back({"Main Menu", [&]() {
                           actionTaken = true;
                           exit = true;
                           goToMainMenu = true;
                       }});

    int idx = 0;
    while (1) {
        actionTaken = false;
        idx = loopOptions(options, idx);

        if (exit) break;

        if (!actionTaken) {
            goToMainMenu = checkLongEscToMainMenu();
            break;
        }
    }

    if (picked && selected != nullptr) { outCode = IRCode(selected); }

    options.clear();
    resetCodesArray();
    delay(100);
    while (check(EscPress)) delay(10);

    if (!goToMainMenu) { returnToMenu = false; }

    if (picked) return 0;
    return goToMainMenu ? 2 : 1;
}

// ============================================================
//  IR Timed Transmit
//  Pick a source (Custom IR file / TV-B-Gone / Record New Signal),
//  pick a delay, then wait -- the pick fires automatically once the
//  countdown reaches zero. ESC during the countdown cancels cleanly.
// ============================================================

namespace {

enum class TimedIrSource { NONE, CUSTOM_FILE_ALL, CUSTOM_FILE_CMD, TVBGONE, RECORDED };

// Picks a recent IR code into outCode without transmitting it immediately.
bool pickRecentIrCode(IRCode &outCode) {
    options = {};
    bool picked = false;
    IRCode *selected = nullptr;

    for (auto recent_ircode : recent_ircodes) {
        if (recent_ircode->filepath == "") continue;
        options.push_back({recent_ircode->filepath.c_str(), [recent_ircode, &selected, &picked]() {
                               selected = recent_ircode;
                               picked = true;
                           }});
    }

    if (options.empty()) {
        displayRedStripe("No recent IR codes");
        delay(1200);
        return false;
    }

    options.push_back({"Menu", yield});
    loopOptions(options);
    options.clear();

    if (picked && selected != nullptr) {
        outCode = IRCode(selected);
        return true;
    }
    return false;
}

// Truncates a label to fit cleanly inside the bordered screen at the active text size.
String fitDisplayLabel(const String &text, int maxWidthPx) {
    if (tft.textWidth(text.c_str()) <= maxWidthPx) return text;
    String out = text;
    while (out.length() > 3 && tft.textWidth((out + "...").c_str()) > maxWidthPx) {
        out.remove(out.length() - 1);
    }
    return out + "...";
}

String formatDurationHuman(int totalSeconds) {
    int mins = totalSeconds / 60;
    int secs = totalSeconds % 60;
    if (mins > 0 && secs > 0) return String(mins) + "m " + String(secs) + "s";
    if (mins > 0) return String(mins) + " min";
    return String(secs) + " sec";
}

// Shows a delay picker (presets + custom min/sec) and returns seconds, or -1 if
// the user backed out.
int pickDelaySeconds() {
    int seconds = -1;
    enum class CustomUnit { NONE, MINUTES, SECONDS } customUnit = CustomUnit::NONE;

    options = {
        {"1 minute",       [&]() { seconds = 60; }                  },
        {"5 minutes",      [&]() { seconds = 5 * 60; }              },
        {"10 minutes",     [&]() { seconds = 10 * 60; }             },
        {"20 minutes",     [&]() { seconds = 20 * 60; }             },
        {"30 minutes",     [&]() { seconds = 30 * 60; }             },
        {"60 minutes",     [&]() { seconds = 60 * 60; }             },
        {"Custom (min)...",[&]() { customUnit = CustomUnit::MINUTES; }},
        {"Custom (sec)...",[&]() { customUnit = CustomUnit::SECONDS; }},
    };
    loopOptions(options);

    if (customUnit == CustomUnit::MINUTES) {
        String txt = num_keyboard("10", 3, "Minutes (1-999):");
        if (txt == "\x1B" || txt == "") return -1;
        int m = txt.toInt();
        if (m <= 0) return -1;
        seconds = m * 60;
    } else if (customUnit == CustomUnit::SECONDS) {
        String txt = num_keyboard("30", 4, "Seconds (1-9999):");
        if (txt == "\x1B" || txt == "") return -1;
        int s = txt.toInt();
        if (s <= 0) return -1;
        seconds = s;
    }
    return seconds;
}

// Blocking countdown with a live progress bar. ESC cancels (returns false).
// Returns true once the full duration has elapsed.
bool runCountdown(int totalSeconds, const String &label) {
    unsigned long startMs = millis();
    unsigned long totalMs = (unsigned long)totalSeconds * 1000UL;
    unsigned long endMs = startMs + totalMs;
    int lastShown = -1;

    int barX = 20, barY = tftHeight - 30, barW = tftWidth - 40, barH = 14;

    drawMainBorder();
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FM);
    tft.drawCentreString(fitDisplayLabel(label, tftWidth - 20), tftWidth / 2, 26, 1);
    tft.setTextSize(FP);
    tft.setCursor(barX, barY + barH + 4);
    tft.println("ESC to cancel");
    tft.drawRect(barX, barY, barW, barH, bruceConfig.priColor);

    while (true) {
        if (check(EscPress)) {
            while (check(EscPress)) delay(10);
            return false;
        }

        long leftMs = (long)(endMs - millis());
        if (leftMs <= 0) break;

        int leftSec = (leftMs + 999) / 1000;
        if (leftSec != lastShown) {
            lastShown = leftSec;

            char buf[20];
            if (leftSec >= 3600) {
                int hh = leftSec / 3600;
                int mm = (leftSec % 3600) / 60;
                int ss = leftSec % 60;
                snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hh, mm, ss);
            } else {
                int mm = leftSec / 60;
                int ss = leftSec % 60;
                snprintf(buf, sizeof(buf), "%02d:%02d", mm, ss);
            }

            tft.fillRect(10, 48, tftWidth - 20, 40, bruceConfig.bgColor);
            tft.setTextSize(leftSec >= 3600 ? 2 : 3);
            tft.drawCentreString(buf, tftWidth / 2, 55, 1);
            tft.setTextSize(FP);

            float prog = (totalSeconds > 0) ? (float)(totalSeconds - leftSec) / (float)totalSeconds : 1.0f;
            int fillW = (int)((barW - 2) * prog);
            if (fillW > 0) tft.fillRect(barX + 1, barY + 1, fillW, barH - 2, bruceConfig.priColor);
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    // Fill progress bar to 100% upon completion
    tft.fillRect(barX + 1, barY + 1, barW - 2, barH - 2, bruceConfig.priColor);
    return true;
}

// ---- branch: Custom IR file --------------------------------------
bool pickCustomIrSource(TimedIrSource &source, FS *&fs, String &filepath, IRCode &code) {
    checkIrTxPin();
    fs = NULL;
    bool pickedRecent = false;

    options = {
        {"Recent",   [&]() { pickedRecent = true; }},
        {"LittleFS", [&]() { fs = &LittleFS; }    },
        {"Menu",     yield                        },
    };
    if (setupSdCard()) options.insert(options.begin(), {"SD Card", [&]() { fs = &SD; }});
    loopOptions(options);

    if (pickedRecent) {
        if (pickRecentIrCode(code)) {
            source = TimedIrSource::CUSTOM_FILE_CMD;
            return true;
        }
        return false;
    }

    if (fs == NULL) return false;

    if (!(*fs).exists("/BruceIR")) (*fs).mkdir("/BruceIR");
    String startPath = "/BruceIR";

    while (true) {
        filepath = loopSD(*fs, true, "IR", startPath);
        if (filepath == "") return false;

        startPath = filepath.substring(0, filepath.lastIndexOf('/'));
        if (startPath == "") startPath = "/";

        bool spamAll = false;
        bool exitPicked = false;
        options = {
            {"Choose cmd", [&]() { spamAll = false; }   },
            {"Spam all",   [&]() { spamAll = true; }    },
            {"Menu",       [&]() { exitPicked = true; } },
        };
        loopOptions(options);
        if (exitPicked) return false;

        if (spamAll) {
            source = TimedIrSource::CUSTOM_FILE_ALL;
            return true;
        }

        int result = pickCmdIrFile(fs, filepath, code);
        if (result == 0) {
            source = TimedIrSource::CUSTOM_FILE_CMD;
            return true;
        }
        if (result == 2) return false;
    }
}

// ---- branch: TV-B-Gone ---------------------------------------------
bool pickTvBGoneRegion(uint8_t &region) {
    bool picked = false;
    options = {
        {"Region NA", [&]() { region = 1; picked = true; }}, // matches NA in TV-B-Gone.cpp
        {"Region EU", [&]() { region = 0; picked = true; }}, // matches EU in TV-B-Gone.cpp
        {"Menu",      yield                                },
    };
    loopOptions(options);
    return picked;
}

// ---- branch: Record New Signal --------------------------------------
bool recordNewSignal(IRCode &code) {
    IrRead irReader(true /* headless: skip its own source-type menu */);
    return irReader.captureOneSignal(code);
}

} // namespace

void timedIrTransmitMenu() {
    TimedIrSource source = TimedIrSource::NONE;
    FS *fs = NULL;
    String filepath = "";
    IRCode code;
    uint8_t region = 1;

    bool ready = false;
    options = {
        {"Custom IR File",    [&]() { ready = pickCustomIrSource(source, fs, filepath, code); }},
        {"TV-B-Gone",
         [&]() {
             ready = pickTvBGoneRegion(region);
             if (ready) source = TimedIrSource::TVBGONE;
         }                                                                                      },
        {"Record New Signal",
         [&]() {
             ready = recordNewSignal(code);
             if (ready) source = TimedIrSource::RECORDED;
         }                                                                                      },
    };
    addOptionToMainMenu();
    loopOptions(options);

    if (!ready || source == TimedIrSource::NONE) return;

    int totalSeconds = pickDelaySeconds();
    if (totalSeconds <= 0) return;

    String label;
    switch (source) {
        case TimedIrSource::CUSTOM_FILE_ALL: {
            int slash = filepath.lastIndexOf('/');
            label = "All: " + (slash >= 0 ? filepath.substring(slash + 1) : filepath);
            break;
        }
        case TimedIrSource::CUSTOM_FILE_CMD:
            label = "Cmd: " + (code.name.length() ? code.name : code.filepath);
            break;
        case TimedIrSource::TVBGONE:
            label = region == 1 ? "TV-B-Gone (NA)" : "TV-B-Gone (EU)";
            break;
        case TimedIrSource::RECORDED:
            label = "Recorded signal";
            break;
        default: label = ""; break;
    }

    // Confirmation screen
    drawMainBorder();
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FP);
    tft.setCursor(10, 30);
    tft.println(fitDisplayLabel(label, tftWidth - 20));
    tft.println("Delay: " + formatDurationHuman(totalSeconds));
    tft.println("");
    tft.println("Will fire automatically.");
    tft.println("SEL=start  ESC=cancel");

    while (true) {
        if (check(SelPress)) {
            while (check(SelPress)) delay(10);
            break;
        }
        if (check(EscPress)) {
            while (check(EscPress)) delay(10);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    bool completed = runCountdown(totalSeconds, label);

    drawMainBorder();
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    if (!completed) {
        displayRedStripe("Cancelled");
        delay(1200);
        return;
    }

    tft.setTextSize(FM);
    tft.drawCentreString("Firing...", tftWidth / 2, 50, 1);

    switch (source) {
        case TimedIrSource::CUSTOM_FILE_ALL: txIrFile(fs, filepath); break;
        case TimedIrSource::CUSTOM_FILE_CMD:
        case TimedIrSource::RECORDED:        sendIRCommand(&code, true); break;
        case TimedIrSource::TVBGONE:         StartTvBGoneForRegion(region); break;
        default: break;
    }

    drawMainBorder();
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FM);
    tft.drawCentreString("Done!", tftWidth / 2, 50, 1);
    delay(1200);
}
