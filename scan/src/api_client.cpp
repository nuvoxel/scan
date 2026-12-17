#include "api_client.h"
#include "device_identity.h"
#include "environment.h"
#include "printer.h"
#include "color.h"
#include "tls_certs.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "bambu_tag.h"

ApiClient apiClient;

static Preferences prefs;
static WiFiClientSecure& getSecureClient() {
    static WiFiClientSecure client;
    static bool init = false;
    if (!init) {
        client.setCACert(NUVOXEL_ROOT_CA);
        client.setTimeout(15);
        init = true;
    }
    client.stop();  // Ensure clean state for each request
    return client;
}

// Add standard auth + identity headers to an HTTP request
static void addAuthHeaders(HTTPClient& http, const char* deviceToken, const char* apiKey) {
    if (deviceToken[0] != '\0') {
        http.addHeader("X-Device-Token", deviceToken);
    } else if (apiKey[0] != '\0') {
        http.addHeader("X-API-Key", apiKey);
    }
    // Hardware-rooted identity (eFuse HMAC-derived secret)
    if (deviceIdentity.isProvisioned()) {
        http.addHeader("X-Device-Secret", deviceIdentity.getDeviceSecret());
        http.addHeader("X-Hardware-Id", deviceIdentity.getHardwareId());
    }
}

void ApiClient::begin() {
    memset(_ssid, 0, sizeof(_ssid));
    memset(_password, 0, sizeof(_password));
    memset(_apiUrl, 0, sizeof(_apiUrl));
    memset(_apiKey, 0, sizeof(_apiKey));
    memset(_stationId, 0, sizeof(_stationId));
    memset(_deviceToken, 0, sizeof(_deviceToken));
    memset(_pairingCode, 0, sizeof(_pairingCode));
    _wifiConfigured = false;
    _paired = false;

    loadConfig();

    // If we have a device token, we may already be paired
    if (_deviceToken[0] != '\0') {
        _paired = true;  // Assume paired if we have a saved token
    }

    if (_ssid[0] != '\0') {
        _wifiConfigured = true;
        Serial.printf("  WiFi: SSID=%s\n", _ssid);
    } else {
        Serial.println("  WiFi: not configured (use 'wifi <ssid> <pass>' command)");
    }

    if (_apiUrl[0] == '\0') {
        strncpy(_apiUrl, DEFAULT_API_URL, sizeof(_apiUrl) - 1);
    }
    Serial.printf("  API: %s\n", _apiUrl);

    if (_stationId[0] == '\0') {
        // Generate from MAC address
        uint8_t mac[6];
        WiFi.macAddress(mac);
        snprintf(_stationId, sizeof(_stationId), "scan-%02X%02X%02X",
            mac[3], mac[4], mac[5]);
    }
    Serial.printf("  Station ID: %s\n", _stationId);
}

bool ApiClient::connectWiFi() {
    if (!_wifiConfigured) return false;
    if (WiFi.status() == WL_CONNECTED) return true;

    Serial.printf("Connecting to WiFi: %s...\n", _ssid);
    WiFi.setTxPower(WIFI_POWER_19_5dBm);  // Max TX power for best range
    WiFi.begin(_ssid, _password);

    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED &&
           millis() - start < WIFI_CONNECT_TIMEOUT_MS) {
        delay(250);
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("  WiFi connected: %s (RSSI %d dBm)\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
        return true;
    }

    Serial.println("  WiFi connection failed");
    return false;
}

bool ApiClient::isWiFiConnected() {
    return WiFi.status() == WL_CONNECTED;
}

void ApiClient::setCredentials(const char* ssid, const char* password) {
    strncpy(_ssid, ssid, sizeof(_ssid) - 1);
    strncpy(_password, password, sizeof(_password) - 1);
    _wifiConfigured = true;
    saveConfig();
}

void ApiClient::setApiUrl(const char* url) {
    strncpy(_apiUrl, url, sizeof(_apiUrl) - 1);
    saveConfig();
}

void ApiClient::setApiKey(const char* key) {
    strncpy(_apiKey, key, sizeof(_apiKey) - 1);
    saveConfig();
}

void ApiClient::setStationId(const char* id) {
    strncpy(_stationId, id, sizeof(_stationId) - 1);
    saveConfig();
}

void ApiClient::setMqttUrl(const char* url) {
    strncpy(_mqttUrl, url, sizeof(_mqttUrl) - 1);
    saveConfig();
}

void ApiClient::setCapabilities(const DeviceCapabilities& caps) {
    _capabilities = caps;
}

// ==================== API Calls ====================

ApiStatus ApiClient::postScan(const ScanResult& scan, const TagData* tagData,
                               ScanResponse& response) {
    response.clear();

    if (!isWiFiConnected()) return API_NO_WIFI;
    if (_apiUrl[0] == '\0') return API_CONNECT_FAILED;

    String url = String(_apiUrl) + "/api/v1/scan";
    String payload = buildScanPayload(scan, tagData);

    HTTPClient http;
    http.begin(getSecureClient(), url);
    http.addHeader("Content-Type", "application/json");
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.setTimeout(API_TIMEOUT_MS);

    int httpCode = http.POST(payload);

    if (httpCode <= 0) {
        http.end();
        return API_CONNECT_FAILED;
    }

    if (httpCode == 401 || httpCode == 403) {
        Serial.printf("API auth failed: HTTP %d\n", httpCode);
        http.end();
        return API_AUTH_FAILED;
    }

    if (httpCode != 200 && httpCode != 201) {
        Serial.printf("API error: HTTP %d\n", httpCode);
        http.end();
        return API_HTTP_ERROR;
    }

    String body = http.getString();
    http.end();

    if (!parseResponse(body, response)) {
        return API_PARSE_ERROR;
    }

    return API_OK;
}

// "keyA" as the server sends it: 16 strings of 12 hex digits.
static bool parseKeySet(JsonArray a, uint8_t keyA[96]) {
    if (a.size() != 16) return false;
    for (int s = 0; s < 16; s++) {
        const char* h = a[s] | "";
        if (strlen(h) != 12) return false;
        for (int i = 0; i < 6; i++) {
            char b[3] = { h[i * 2], h[i * 2 + 1], 0 };
            keyA[s * 6 + i] = (uint8_t)strtoul(b, nullptr, 16);
        }
    }
    return true;
}

ApiStatus ApiClient::fetchTagKeys(const uint8_t uid[4], uint8_t keyA[MAX_KEY_SETS][96], uint8_t& sets) {
    sets = 0;
    if (!isWiFiConnected()) return API_NO_WIFI;
    if (_apiUrl[0] == '\0' || !isPaired()) return API_AUTH_FAILED;

    char uidHex[9];
    snprintf(uidHex, sizeof(uidHex), "%02X%02X%02X%02X", uid[0], uid[1], uid[2], uid[3]);

    // Its own client: this runs on the NFC task, alongside other requests.
    WiFiClientSecure client;
    client.setCACert(NUVOXEL_ROOT_CA);
    client.setTimeout(5);
    HTTPClient http;
    http.begin(client, String(_apiUrl) + "/api/v1/tags/keys");
    http.addHeader("Content-Type", "application/json");
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.setTimeout(3000);
    int code = http.POST(String("{\"uid\":\"") + uidHex + "\"}");
    if (code != 200) {
        Serial.printf("Tag keys: HTTP %d\n", code);
        http.end();
        return code <= 0 ? API_CONNECT_FAILED : (code == 401 || code == 403) ? API_AUTH_FAILED : API_HTTP_ERROR;
    }
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, http.getString());
    http.end();
    if (err) return API_PARSE_ERROR;
    for (JsonObject set : doc["sets"].as<JsonArray>()) {
        if (sets < MAX_KEY_SETS && parseKeySet(set["keyA"].as<JsonArray>(), keyA[sets])) sets++;
    }
    // A server from before there were sets answers with one.
    if (sets == 0 && parseKeySet(doc["keyA"].as<JsonArray>(), keyA[0])) sets = 1;
    return sets ? API_OK : API_PARSE_ERROR;
}

ApiStatus ApiClient::pollResult(const char* scanId, ScanResponse& response) {
    response.clear();

    if (!isWiFiConnected()) return API_NO_WIFI;
    if (_apiUrl[0] == '\0') return API_CONNECT_FAILED;

    String url = String(_apiUrl) + "/api/v1/scan/" + scanId + "/status";

    HTTPClient http;
    http.begin(getSecureClient(), url);
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.setTimeout(API_TIMEOUT_MS);

    int httpCode = http.GET();

    if (httpCode <= 0) {
        http.end();
        return API_CONNECT_FAILED;
    }

    if (httpCode == 401 || httpCode == 403) {
        http.end();
        return API_AUTH_FAILED;
    }

    if (httpCode != 200) {
        http.end();
        return API_HTTP_ERROR;
    }

    String body = http.getString();
    http.end();

    if (!parseResponse(body, response)) {
        return API_PARSE_ERROR;
    }

    return API_OK;
}

// ==================== Environment Reporting ====================

void ApiClient::postEnvironment(const EnvData& env) {
    if (!isWiFiConnected() || !isPaired()) return;

    String url = String(_apiUrl) + "/api/v1/environment";

    JsonDocument doc;
    doc["stationId"] = _stationId;
    doc["temperatureC"] = env.temperatureC;
    doc["humidity"] = env.humidity;
    if (env.pressureHPa > 0) doc["pressureHPa"] = env.pressureHPa;

    String payload;
    serializeJson(doc, payload);

    HTTPClient http;
    http.begin(getSecureClient(), url);
    http.addHeader("Content-Type", "application/json");
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.setTimeout(API_TIMEOUT_MS);

    int httpCode = http.POST(payload);
    if (httpCode == 200 || httpCode == 201) {
        Serial.printf("[Env] Reported: T=%.1fC H=%.0f%%\n", env.temperatureC, env.humidity);
    } else {
        Serial.printf("[Env] Report failed: HTTP %d\n", httpCode);
    }
    http.end();
}

// ==================== Payload Building ====================

String ApiClient::buildScanPayload(const ScanResult& scan, const TagData* tagData, const char* targetSlotId) {
    JsonDocument doc;

    doc["stationId"] = _stationId;
    doc["firmwareVersion"] = FW_VERSION;
    doc["sku"] = FW_SKU;

    // Weight
    if (scan.weight.valid) {
        JsonObject w = doc["weight"].to<JsonObject>();
        w["grams"] = scan.weight.grams;
        w["stable"] = scan.weight.stable;
    }

    // NFC
    if (scan.nfcPresent && tagData) {
        JsonObject nfc = doc["nfc"].to<JsonObject>();
        nfc["present"] = true;
        nfc["uid"] = scan.nfcUid;
        nfc["uidLength"] = scan.nfcUidLen;
        nfc["tagType"] = scan.nfcTagType;

        // Hex-encode raw tag data (pre-allocated buffer to avoid String fragmentation)
        if (tagData->valid) {
            if (tagData->type == TAG_MIFARE_CLASSIC) {
                // Encode ALL NUM_SECTORS so sector indices stay aligned.
                // Failed sectors will contain zeros — sectorOk bitmask tells the
                // server which sectors actually have valid data.
                int hexLen = TagData::NUM_SECTORS * 3 * 16 * 2;
                char* hexBuf = (char*)malloc(hexLen + 1);
                if (hexBuf) {
                    int pos = 0;
                    for (int s = 0; s < TagData::NUM_SECTORS; s++) {
                        for (int b = 0; b < 3; b++) {
                            for (int i = 0; i < 16; i++) {
                                pos += snprintf(hexBuf + pos, hexLen - pos + 1, "%02X",
                                                tagData->sector_data[s][b][i]);
                            }
                        }
                    }
                    hexBuf[pos] = '\0';
                    nfc["rawData"] = hexBuf;
                    free(hexBuf);
                }
                nfc["sectorsRead"] = tagData->sectors_read;
                // Send sector_ok bitmask so server knows which sectors are valid
                uint16_t sectorOkBits = 0;
                for (int i = 0; i < TagData::NUM_SECTORS; i++) {
                    if (tagData->sector_ok[i]) sectorOkBits |= (1 << i);
                }
                nfc["sectorOk"] = sectorOkBits;
            } else if (tagData->type == TAG_ISO15693 || tagData->type == TAG_NTAG) {
                int hexLen = tagData->pages_read * 4 * 2;
                char* hexBuf = (char*)malloc(hexLen + 1);
                if (hexBuf) {
                    int pos = 0;
                    for (int p = 0; p < tagData->pages_read; p++) {
                        for (int i = 0; i < 4; i++) {
                            pos += snprintf(hexBuf + pos, hexLen - pos + 1, "%02X",
                                            tagData->page_data[p][i]);
                        }
                    }
                    hexBuf[pos] = '\0';
                    nfc["rawData"] = hexBuf;
                    free(hexBuf);
                }
                nfc["pagesRead"] = tagData->pages_read;
            }
        }
    }

    // Color sensor data (any sensor type)
    if (scan.color.valid) {
        JsonObject c = doc["color"].to<JsonObject>();
        const char* sensorNames[] = {"none", "as7341", "as7265x", "tcs34725", "opt4048", "as7343", "as7331"};
        c["sensor"] = sensorNames[scan.color.sensorType];
        c["channelCount"] = scan.color.channelCount;

        // Raw channel array (unified across all sensor types)
        JsonArray ch = c["channels"].to<JsonArray>();
        for (int i = 0; i < scan.color.channelCount; i++) {
            ch.add(scan.color.channels[i]);
        }

        // Sensor-specific named fields
        if (scan.color.sensorType == COLOR_AS7341 || scan.color.sensorType == COLOR_AS7343 || scan.color.sensorType == COLOR_AS7265X) {
            c["f1_415nm"] = scan.color.f1_415nm;
            c["f2_445nm"] = scan.color.f2_445nm;
            c["f3_480nm"] = scan.color.f3_480nm;
            c["f4_515nm"] = scan.color.f4_515nm;
            c["f5_555nm"] = scan.color.f5_555nm;
            c["f6_590nm"] = scan.color.f6_590nm;
            c["f7_630nm"] = scan.color.f7_630nm;
            c["f8_680nm"] = scan.color.f8_680nm;
            c["clear"] = scan.color.clear;
            c["nir"] = scan.color.nir;
        }
        if (scan.color.sensorType == COLOR_TCS34725) {
            c["r"] = scan.color.rgbc_r;
            c["g"] = scan.color.rgbc_g;
            c["b"] = scan.color.rgbc_b;
            c["c"] = scan.color.rgbc_c;
            c["colorTemp"] = scan.color.colorTemp;
            c["lux"] = scan.color.lux;
        }
        if (scan.color.sensorType == COLOR_OPT4048) {
            c["cie_x"] = scan.color.cie_x;
            c["cie_y"] = scan.color.cie_y;
            c["cie_z"] = scan.color.cie_z;
            c["lux"] = scan.color.opt_lux;
        }
        if (scan.color.sensorType == COLOR_AS7331) {
            c["uva"] = scan.color.uva;
            c["uvb"] = scan.color.uvb;
            c["uvc"] = scan.color.uvc;
        }
    }

    // Ambient light baseline (measured at boot with empty platform)
    if (colorSensor.hasAmbient()) {
        const ColorData& amb = colorSensor.getAmbient();
        JsonObject a = doc["colorAmbient"].to<JsonObject>();
        a["sensor"] = doc["color"]["sensor"];
        JsonArray ach = a["channels"].to<JsonArray>();
        for (int i = 0; i < amb.channelCount; i++) {
            ach.add(amb.channels[i]);
        }
    }

    // Turntable
    if (scan.turntable.homed) {
        doc["turntableAngle"] = scan.turntable.angleDeg;
    }

    // Target slot override (user selected a different return location)
    if (targetSlotId && targetSlotId[0]) {
        doc["targetSlotId"] = targetSlotId;
    }

    String output;
    serializeJson(doc, output);
    return output;
}

bool ApiClient::parseResponse(const String& json, ScanResponse& response) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, json);
    if (err) {
        Serial.printf("JSON parse error: %s\n", err.c_str());
        return false;
    }

    response.identified = doc["identified"] | false;
    response.confidence = doc["confidence"] | 0.0f;
    response.needsCamera = doc["needsCamera"] | false;

    const char* type = doc["itemType"];
    if (type) strncpy(response.itemType, type, sizeof(response.itemType) - 1);

    const char* name = doc["itemName"];
    if (name) strncpy(response.itemName, name, sizeof(response.itemName) - 1);

    const char* suggestion = doc["suggestion"];
    if (suggestion) strncpy(response.suggestion, suggestion, sizeof(response.suggestion) - 1);

    const char* scanId = doc["scanId"];
    if (scanId) strncpy(response.scanId, scanId, sizeof(response.scanId) - 1);

    const char* sessionId = doc["sessionId"];
    if (sessionId) strncpy(response.sessionId, sessionId, sizeof(response.sessionId) - 1);

    // Display fields from server-side NFC parsing
    const char* mat = doc["material"];
    if (mat) strncpy(response.material, mat, sizeof(response.material) - 1);

    response.colorR = doc["colorR"] | 0;
    response.colorG = doc["colorG"] | 0;
    response.colorB = doc["colorB"] | 0;
    response.nozzleTempMin = doc["nozzleTempMin"] | 0;
    response.nozzleTempMax = doc["nozzleTempMax"] | 0;
    response.bedTemp = doc["bedTemp"] | 0;

    const char* tagFmt = doc["nfcTagFormat"];
    if (tagFmt) strncpy(response.nfcTagFormat, tagFmt, sizeof(response.nfcTagFormat) - 1);

    const char* cHex = doc["colorHex"];
    if (cHex) strncpy(response.colorHex, cHex, sizeof(response.colorHex) - 1);

    // Spool return flow — existing item in inventory
    response.isExisting = doc["isExisting"] | false;
    const char* retLoc = doc["returnLocation"];
    if (retLoc) strncpy(response.returnLocation, retLoc, sizeof(response.returnLocation) - 1);
    const char* existId = doc["existingItemId"];
    if (existId) strncpy(response.existingItemId, existId, sizeof(response.existingItemId) - 1);

    return true;
}

// ==================== Shared Capabilities JSON ====================

String ApiClient::buildCapabilitiesJson() const {
    JsonDocument caps;
    auto addSensor = [&](const char* key, const SensorInfo& s) {
        if (!s.detected) return;
        JsonObject obj = caps[key].to<JsonObject>();
        obj["detected"] = true;
        if (s.chip[0]) obj["chip"] = s.chip;
        if (s.interface[0]) obj["interface"] = s.interface;
        if (s.i2cAddr > 0) {
            char addr[8];
            snprintf(addr, sizeof(addr), "0x%02X", s.i2cAddr);
            obj["address"] = addr;
        }
        if (s.pin1 >= 0) obj["pin"] = s.pin1;
        if (s.pin2 >= 0) obj["pin2"] = s.pin2;
    };
    addSensor("nfc", _capabilities.nfc);
    addSensor("scale", _capabilities.scale);
    addSensor("colorSensor", _capabilities.colorSensor);
    addSensor("display", _capabilities.display);
    addSensor("environment", _capabilities.environment);
    addSensor("touch", _capabilities.touch);
    addSensor("battery", _capabilities.battery);

    if (_capabilities.printer.detected) {
        JsonObject p = caps["printer"].to<JsonObject>();
        p["detected"] = true;
        if (_capabilities.printer.model[0]) p["model"] = _capabilities.printer.model;
        if (_capabilities.printer.connection[0]) p["connection"] = _capabilities.printer.connection;
        if (_capabilities.printer.labelWidthMm > 0) p["labelWidthMm"] = _capabilities.printer.labelWidthMm;
        if (_capabilities.printer.labelHeightMm > 0) p["labelHeightMm"] = _capabilities.printer.labelHeightMm;
        if (_capabilities.printer.dpi > 0) p["dpi"] = _capabilities.printer.dpi;
        if (_capabilities.printer.protocol[0]) p["protocol"] = _capabilities.printer.protocol;
        if (_capabilities.printer.bleAddr[0]) p["bleAddr"] = _capabilities.printer.bleAddr;

        // Runtime state from the actual printer connection
        const auto& ps = labelPrinter.getState();
        if (ps.deviceName[0]) p["bleName"] = ps.deviceName;
        if (ps.namePrefix[0]) p["bleNamePrefix"] = ps.namePrefix;
        if (ps.serviceUUIDs[0]) p["bleServiceUUIDs"] = ps.serviceUUIDs;
        p["battery"] = ps.batteryPercent;
        p["paperLoaded"] = ps.paperLoaded;
        p["coverClosed"] = ps.coverClosed;
        if (ps.serialNumber > 0) p["serialNumber"] = ps.serialNumber;
        if (ps.firmwareVersion[0]) p["firmware"] = ps.firmwareVersion;
        p["transport"] = (ps.transport == TRANSPORT_BLE) ? "BLE" : "none";
    }
    caps["turntable"] = _capabilities.turntable;
    caps["camera"] = _capabilities.camera;

    String output;
    serializeJson(caps, output);
    return output;
}

// ==================== Device Pairing ====================

ApiStatus ApiClient::requestPairingCode(char* codeOut, size_t codeLen) {
    if (!isWiFiConnected()) return API_NO_WIFI;
    if (_apiUrl[0] == '\0') return API_CONNECT_FAILED;

    String url = String(_apiUrl) + "/api/v1/devices/pair";

    JsonDocument doc;
    doc["hardwareId"] = _stationId;
    doc["sku"] = FW_SKU;
    doc["firmwareVersion"] = FW_VERSION;
    doc["firmwareChannel"] = FW_CHANNEL;

    // Hardware-rooted identity
    if (deviceIdentity.isProvisioned()) {
        doc["deviceSecret"] = deviceIdentity.getDeviceSecret();
        doc["efuseId"] = deviceIdentity.getHardwareId();
    }

    // Embed capabilities into the pairing request
    JsonDocument capsDoc;
    deserializeJson(capsDoc, buildCapabilitiesJson());
    doc["capabilities"] = capsDoc;

    String payload;
    serializeJson(doc, payload);

    HTTPClient http;
    http.begin(getSecureClient(), url);
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(API_TIMEOUT_MS);

    int httpCode = http.POST(payload);

    if (httpCode <= 0) {
        http.end();
        return API_CONNECT_FAILED;
    }

    if (httpCode != 200) {
        Serial.printf("[Pair] HTTP %d\n", httpCode);
        http.end();
        return API_HTTP_ERROR;
    }

    String body = http.getString();
    http.end();

    JsonDocument resp;
    if (deserializeJson(resp, body)) return API_PARSE_ERROR;

    const char* token = resp["deviceToken"];
    if (!token) return API_PARSE_ERROR;

    // Save new token regardless
    strncpy(_deviceToken, token, sizeof(_deviceToken) - 1);

    // Server may return paired:true if device is already claimed
    bool alreadyPaired = resp["paired"] | false;
    if (alreadyPaired) {
        _paired = true;
        memset(_pairingCode, 0, sizeof(_pairingCode));
        saveConfig();
        Serial.println("[Pair] Already paired (token refreshed)");
        codeOut[0] = '\0';
        return API_OK;
    }

    // New pairing — show code to user
    const char* code = resp["pairingCode"];
    if (code) {
        strncpy(_pairingCode, code, sizeof(_pairingCode) - 1);
        strncpy(codeOut, code, codeLen - 1);
        codeOut[codeLen - 1] = '\0';
        _paired = false;
        saveConfig();
        Serial.printf("[Pair] Code: %s\n", code);
        return API_OK;
    }

    return API_PARSE_ERROR;
}

ApiStatus ApiClient::pollPairingStatus(bool& paired) {
    paired = false;
    if (!isWiFiConnected()) return API_NO_WIFI;
    if (_apiUrl[0] == '\0') return API_CONNECT_FAILED;
    if (_deviceToken[0] == '\0') return API_CONNECT_FAILED;

    String url = String(_apiUrl) + "/api/v1/devices/pair?token=" + String(_deviceToken);

    HTTPClient http;
    http.begin(getSecureClient(), url);
    http.setTimeout(API_TIMEOUT_MS);

    int httpCode = http.GET();

    if (httpCode <= 0) {
        http.end();
        return API_CONNECT_FAILED;
    }

    String body = http.getString();
    http.end();

    if (httpCode != 200) return API_HTTP_ERROR;

    JsonDocument resp;
    if (deserializeJson(resp, body)) return API_PARSE_ERROR;

    paired = resp["paired"] | false;
    bool expired = resp["expired"] | false;

    if (paired) {
        _paired = true;
        memset(_pairingCode, 0, sizeof(_pairingCode));
        saveConfig();
        Serial.println("[Pair] Device paired!");
        return API_OK;
    }

    if (expired) {
        Serial.println("[Pair] Code expired");
        return API_EXPIRED;
    }

    return API_OK;
}

void ApiClient::unpair() {
    _paired = false;
    memset(_deviceToken, 0, sizeof(_deviceToken));
    memset(_pairingCode, 0, sizeof(_pairingCode));
    saveConfig();
    Serial.println("[Pair] Device unpaired");
}

bool ApiClient::verifyPairing() {
    if (!isWiFiConnected() || !isPaired()) return false;
    if (_deviceToken[0] == '\0') return false;

    // POST to firmware check endpoint — it validates the device token
    String url = String(_apiUrl) + "/api/v1/firmware/check";
    String payload = "{\"version\":\"" + String(FW_VERSION) + "\",\"sku\":\"" + String(FW_SKU) + "\"}";

    HTTPClient http;
    http.begin(getSecureClient(), url);
    http.addHeader("Content-Type", "application/json");
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.setTimeout(API_TIMEOUT_MS);

    int httpCode = http.POST(payload);
    http.end();

    if (httpCode == 401 || httpCode == 403) {
        Serial.println("[Pair] Token rejected by server — unpairing");
        unpair();
        return false;
    }

    if (httpCode == 200) {
        Serial.println("[Pair] Token verified OK");
        return true;
    }

    // Network error or other — don't unpair, just report
    Serial.printf("[Pair] Verify returned HTTP %d — skipping\n", httpCode);
    return true;  // don't unpair on network errors
}

// ==================== Config Persistence ====================

void ApiClient::loadConfig() {
    prefs.begin("scan-api", true);
    prefs.getString("ssid", _ssid, sizeof(_ssid));
    prefs.getString("pass", _password, sizeof(_password));
    prefs.getString("apiurl", _apiUrl, sizeof(_apiUrl));
    prefs.getString("apikey", _apiKey, sizeof(_apiKey));
    prefs.getString("station", _stationId, sizeof(_stationId));
    prefs.getString("devtoken", _deviceToken, sizeof(_deviceToken));
    prefs.getString("mqtturl", _mqttUrl, sizeof(_mqttUrl));
    _paired = prefs.getBool("paired", false);
    prefs.end();
}

void ApiClient::saveConfig() {
    prefs.begin("scan-api", false);
    prefs.putString("ssid", _ssid);
    prefs.putString("pass", _password);
    prefs.putString("apiurl", _apiUrl);
    prefs.putString("apikey", _apiKey);
    prefs.putString("station", _stationId);
    prefs.putString("devtoken", _deviceToken);
    prefs.putString("mqtturl", _mqttUrl);
    prefs.putBool("paired", _paired);
    prefs.end();
}

bool ApiClient::downloadLabelBitmap(const char* sessionId, int printerWidth, int printerDpi,
                                     uint8_t** bitmapOut, int* widthOut, int* heightOut, int* bytesPerRowOut) {
    if (!sessionId || sessionId[0] == '\0') return false;

    char url[384];
    snprintf(url, sizeof(url),
        "%s/api/v1/label/render?sessionId=%s&width=%d&dpi=%d",
        _apiUrl, sessionId, printerWidth, printerDpi);

    Serial.printf("[Label] GET %s\n", url);

    HTTPClient http;
    http.begin(getSecureClient(), url);
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.setTimeout(API_TIMEOUT_MS);

    // Collect response headers
    const char* headerKeys[] = { "X-Label-Width", "X-Label-Height", "X-Bytes-Per-Row" };
    http.collectHeaders(headerKeys, 3);

    int httpCode = http.GET();

    if (httpCode != 200) {
        Serial.printf("[Label] HTTP %d\n", httpCode);
        http.end();
        return false;
    }

    // Read dimensions from headers
    int labelW = http.header("X-Label-Width").toInt();
    int labelH = http.header("X-Label-Height").toInt();
    int bpr = http.header("X-Bytes-Per-Row").toInt();

    // Fallback calculation
    int contentLen = http.getSize();
    if (bpr <= 0) bpr = (printerWidth + 7) / 8;
    if (labelH <= 0 && contentLen > 0) labelH = contentLen / bpr;
    if (labelW <= 0) labelW = printerWidth;

    int totalBytes = bpr * labelH;
    if (totalBytes <= 0 || totalBytes > 100000) {
        Serial.printf("[Label] Bad size: %dx%d = %d bytes\n", labelW, labelH, totalBytes);
        http.end();
        return false;
    }

    uint8_t* bitmap = (uint8_t*)malloc(totalBytes);
    if (!bitmap) {
        Serial.println("[Label] Out of memory");
        http.end();
        return false;
    }

    // Read bitmap data
    WiFiClient* stream = http.getStreamPtr();
    int bytesRead = 0;
    unsigned long readStart = millis();
    while (bytesRead < totalBytes && (millis() - readStart) < 15000) {
        int avail = stream->available();
        if (avail > 0) {
            int toRead = min(avail, totalBytes - bytesRead);
            int got = stream->readBytes(bitmap + bytesRead, toRead);
            bytesRead += got;
        } else if (!stream->connected()) {
            break;
        } else {
            delay(10);
        }
    }
    http.end();

    if (bytesRead < totalBytes) {
        Serial.printf("[Label] Incomplete: %d/%d bytes\n", bytesRead, totalBytes);
        free(bitmap);
        return false;
    }

    Serial.printf("[Label] Downloaded %dx%d bitmap (%d bytes)\n", labelW, labelH, totalBytes);

    *bitmapOut = bitmap;
    *widthOut = labelW;
    *heightOut = labelH;
    *bytesPerRowOut = bpr;
    return true;
}

bool ApiClient::downloadLabelBitmapByJobId(const char* jobId, int printerWidth, int printerDpi,
                                             uint8_t** bitmapOut, int* widthOut, int* heightOut, int* bytesPerRowOut) {
    if (!jobId || jobId[0] == '\0') return false;

    char url[384];
    snprintf(url, sizeof(url),
        "%s/api/v1/label/render?jobId=%s&width=%d&dpi=%d",
        _apiUrl, jobId, printerWidth, printerDpi);

    Serial.printf("[PrintJob] GET %s\n", url);

    HTTPClient http;
    http.begin(getSecureClient(), url);
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.setTimeout(API_TIMEOUT_MS);

    const char* headerKeys[] = { "X-Label-Width", "X-Label-Height", "X-Bytes-Per-Row" };
    http.collectHeaders(headerKeys, 3);

    int httpCode = http.GET();

    if (httpCode != 200) {
        Serial.printf("[PrintJob] Render HTTP %d\n", httpCode);
        http.end();
        return false;
    }

    int labelW = http.header("X-Label-Width").toInt();
    int labelH = http.header("X-Label-Height").toInt();
    int bpr = http.header("X-Bytes-Per-Row").toInt();

    int contentLen = http.getSize();
    if (bpr <= 0) bpr = (printerWidth + 7) / 8;
    if (labelH <= 0 && contentLen > 0) labelH = contentLen / bpr;
    if (labelW <= 0) labelW = printerWidth;

    int totalBytes = bpr * labelH;
    if (totalBytes <= 0 || totalBytes > 100000) {
        Serial.printf("[PrintJob] Bad size: %dx%d = %d bytes\n", labelW, labelH, totalBytes);
        http.end();
        return false;
    }

    uint8_t* bitmap = (uint8_t*)malloc(totalBytes);
    if (!bitmap) {
        Serial.println("[PrintJob] Out of memory");
        http.end();
        return false;
    }

    WiFiClient* stream = http.getStreamPtr();
    int bytesRead = 0;
    unsigned long readStart = millis();
    while (bytesRead < totalBytes && (millis() - readStart) < 15000) {
        int avail = stream->available();
        if (avail > 0) {
            int toRead = min(avail, totalBytes - bytesRead);
            int got = stream->readBytes(bitmap + bytesRead, toRead);
            bytesRead += got;
        } else if (!stream->connected()) {
            break;
        } else {
            delay(10);
        }
    }
    http.end();

    if (bytesRead < totalBytes) {
        Serial.printf("[PrintJob] Incomplete: %d/%d bytes\n", bytesRead, totalBytes);
        free(bitmap);
        return false;
    }

    Serial.printf("[PrintJob] Downloaded %dx%d bitmap (%d bytes)\n", labelW, labelH, totalBytes);
    *bitmapOut = bitmap;
    *widthOut = labelW;
    *heightOut = labelH;
    *bytesPerRowOut = bpr;
    return true;
}

int ApiClient::pollPrintJobs(char* jobIdOut, size_t jobIdLen) {
    char url[256];
    snprintf(url, sizeof(url), "%s/api/v1/print/jobs?status=pending", _apiUrl);

    HTTPClient http;
    http.begin(getSecureClient(), url);
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.setTimeout(API_TIMEOUT_MS);

    int httpCode = http.GET();
    if (httpCode != 200) {
        Serial.printf("[PrintJob] Poll HTTP %d\n", httpCode);
        http.end();
        return 0;
    }

    String body = http.getString();
    http.end();

    JsonDocument doc;
    if (deserializeJson(doc, body)) {
        Serial.println("[PrintJob] Poll parse error");
        return 0;
    }

    JsonArray jobs = doc["jobs"].as<JsonArray>();
    int count = jobs.size();
    if (count > 0 && jobIdOut) {
        const char* id = jobs[0]["id"];
        if (id) {
            strncpy(jobIdOut, id, jobIdLen - 1);
            jobIdOut[jobIdLen - 1] = '\0';
        }
    }

    return count;
}

bool ApiClient::updatePrintJobStatus(const char* jobId, const char* status, const char* errorMessage) {
    char url[256];
    snprintf(url, sizeof(url), "%s/api/v1/print/jobs", _apiUrl);

    JsonDocument doc;
    doc["jobId"] = jobId;
    doc["status"] = status;
    if (errorMessage && errorMessage[0]) {
        doc["errorMessage"] = errorMessage;
    }

    String payload;
    serializeJson(doc, payload);

    HTTPClient http;
    http.begin(getSecureClient(), url);
    addAuthHeaders(http, _deviceToken, _apiKey);
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(API_TIMEOUT_MS);

    // PATCH method
    int httpCode = http.sendRequest("PATCH", payload);
    http.end();

    Serial.printf("[PrintJob] Status update %s -> %s: HTTP %d\n", jobId, status, httpCode);
    return httpCode == 200;
}

void ApiClient::printStatus() {
    Serial.println("=== API Client ===");
    Serial.printf("  WiFi: %s (%s)\n",
        _wifiConfigured ? _ssid : "not configured",
        isWiFiConnected() ? "connected" : "disconnected");
    if (isWiFiConnected()) {
        Serial.printf("  IP: %s\n", WiFi.localIP().toString().c_str());
        Serial.printf("  RSSI: %d dBm\n", WiFi.RSSI());
    }
    Serial.printf("  API URL: %s\n", _apiUrl[0] ? _apiUrl : "not set");
    Serial.printf("  Station: %s\n", _stationId);
    Serial.printf("  Firmware: v%s (%s) [%s]\n", FW_VERSION, FW_CHANNEL, FW_SKU);
    Serial.printf("  Paired: %s\n", isPaired() ? "yes" : "no");
    if (_pairingCode[0] != '\0') {
        Serial.printf("  Pairing code: %s\n", _pairingCode);
    }
    if (_deviceToken[0] != '\0') {
        Serial.printf("  Device token: %.8s...\n", _deviceToken);
    }
}
