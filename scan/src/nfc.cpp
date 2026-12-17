#include "nfc.h"
#include "bambu_tag.h"
#include "nfc_i2c_bridge.h"
#include <Wire.h>
#include "api_client.h"

// Global instance
NfcScanner nfcScanner;

// NFC via Pico I2C coprocessor
static NfcI2CBridge picoBridge;

// Sector keys from the server, by UID, so a spool put back on the reader is read
// without another request.
struct KeyCacheEntry { uint8_t uid[4]; uint8_t keyA[ApiClient::MAX_KEY_SETS][PICO_KEY_BYTES]; uint8_t sets; };
static KeyCacheEntry keyCache[8];
static uint8_t keyCacheNext = 0;

static const KeyCacheEntry *keysFor(const uint8_t uid[4]) {
    for (auto &e : keyCache) {
        if (e.sets && memcmp(e.uid, uid, 4) == 0) return &e;
    }
    KeyCacheEntry &e = keyCache[keyCacheNext];
    if (apiClient.fetchTagKeys(uid, e.keyA, e.sets) != API_OK) { e.sets = 0; return nullptr; }
    keyCacheNext = (keyCacheNext + 1) % 8;
    memcpy(e.uid, uid, 4);
    return &e;
}

// The coprocessor asks again when a set does not open the tag: which set is next,
// and for which tag.
static uint8_t keySetUid[4];
static uint8_t keySetNext = 0;

// Presence check interval
#define PRESENCE_CHECK_MS 500

// ==================== Init ====================

void NfcScanner::begin() {
    _tag.clear();
    _connected = false;
    _state = NFC_IDLE;
    _nextSector = 0xFF;
    _nextPage = 0xFF;
    _retryPass = 0;

    Serial.printf("  NFC: Pico bridge on I2C 0x55, INT=GPIO%d\n", NFC_PICO_INT_PIN);

    // Retry — Pico may still be booting (takes ~500ms after power-on)
    for (int attempt = 0; attempt < 10; attempt++) {
        if (picoBridge.begin(Wire, NFC_PICO_INT_PIN)) {
            _connected = true;
            _state = NFC_LISTENING;
            Serial.printf("  NFC: Pico coprocessor ready (attempt %d)\n", attempt + 1);
            break;
        }
        delay(200);
    }
    if (!_connected) {
        Serial.println("  NFC: Pico coprocessor not found on I2C bus");
    }
}

// (Pico bridge handles tag data reads via NfcI2CBridge class)

// ==================== Incremental Read Helpers ====================

void NfcScanner::_startRead() {
    _tagData.clear();
    memcpy(_tagData.uid, _tag.uid, _tag.uid_len);
    _tagData.uid_len = _tag.uid_len;

    _retryPass = 0;

    if (_tag.uid_len == 4) {
        _tagData.type = TAG_MIFARE_CLASSIC;
        _nextSector = 0;
        Serial.printf("Scan: new MIFARE Classic tag %s — reading...\n",
            getUidString().c_str());
    } else if (_tag.uid_len == 7) {
        _tagData.type = TAG_NTAG;
        _nextPage = 0;
        Serial.printf("Scan: new NTAG tag %s — reading...\n",
            getUidString().c_str());
    }
}

void NfcScanner::_continueRead() {
    // Pico coprocessor handles all tag reading — nothing to do here
}

void NfcScanner::_finishRead() {
    Serial.printf("Scan: %s tag %s (%d %s read)\n",
        tagTypeName(_tagData.type), getUidString().c_str(),
        _tagData.type == TAG_MIFARE_CLASSIC ? _tagData.sectors_read : _tagData.pages_read,
        _tagData.type == TAG_MIFARE_CLASSIC ? "sectors" : (_tagData.type == TAG_ISO15693 ? "blocks" : "pages"));

    _state = NFC_PRESENT;
    _presenceCheckTime = millis();
}

// ==================== Polling ====================

void NfcScanner::poll() {
    if (!_connected) return;

    unsigned long now = millis();

    switch (_state) {
        case NFC_IDLE:
        case NFC_LISTENING: {
            uint8_t keyUid[4];
            if (picoBridge.needsKeys(keyUid)) {
                // A MIFARE Classic tag: the coprocessor waits for its sector keys.
                const KeyCacheEntry *keys = keysFor(keyUid);
                if (keys) {
                    if (memcmp(keySetUid, keyUid, 4) != 0 || keySetNext >= keys->sets) keySetNext = 0;
                    memcpy(keySetUid, keyUid, 4);
                    bool more = picoBridge.takesKeySets() && keySetNext + 1 < keys->sets;
                    picoBridge.sendKeys(keyUid, keys->keyA[keySetNext], more);
                    Serial.printf("Scan: sector keys sent to the NFC coprocessor (set %d of %d)\n", keySetNext + 1, keys->sets);
                    // After the last one sent, the next request is for a new read.
                    keySetNext = more ? keySetNext + 1 : 0;
                } else {
                    picoBridge.sendNoKeys();
                    Serial.println("Scan: no sector keys (offline or not paired), default key only");
                }
                break;
            }
            if (picoBridge.checkDataReady()) {
                keySetNext = 0;
                TagData newData;
                if (picoBridge.readTagData(newData)) {
                    bool is_new = !_tag.present ||
                        newData.uid_len != _tag.uid_len ||
                        memcmp(newData.uid, _tag.uid, newData.uid_len) != 0;

                    memcpy(_tag.uid, newData.uid, newData.uid_len);
                    _tag.uid_len = newData.uid_len;
                    _tag.last_seen = now;
                    _tag.was_present = _tag.present;
                    _tag.present = true;

                    if (is_new) {
                        _tagData = newData;
                        Serial.printf("Scan: %s tag %s — %d %s read (via Pico)\n",
                            tagTypeName(_tagData.type), getUidString().c_str(),
                            _tagData.type == TAG_MIFARE_CLASSIC ? _tagData.sectors_read : _tagData.pages_read,
                            _tagData.type == TAG_MIFARE_CLASSIC ? "sectors" : "pages/blocks");
                    }

                    _state = NFC_PRESENT;
                    _presenceCheckTime = now;
                    picoBridge.ack();
                }
            } else if (_tag.present) {
                uint8_t status = picoBridge.readStatus();
                if (!(status & PICO_STATUS_TAG_PRESENT)) {
                    if (now - _tag.last_seen >= NFC_TIMEOUT_MS) {
                        _tag.present = false;
                        _tagData.clear();
                        Serial.println("Scan: tag removed (via Pico)");
                    }
                } else {
                    _tag.last_seen = now;
                }
            }
            break;
        }

        case NFC_READING: {
            bool reading = (_nextSector != 0xFF || _nextPage != 0xFF);
            if (reading) {
                _continueRead();
            } else {
                _state = NFC_PRESENT;
                _presenceCheckTime = now;
            }
            break;
        }

        case NFC_PRESENT: {
            if (now - _presenceCheckTime >= PRESENCE_CHECK_MS) {
                _presenceCheckTime = now;
                _state = NFC_LISTENING;  // Go back to check for card
            }
            break;
        }
    }
}

// ==================== Getters ====================

bool NfcScanner::isTagPresent() { return _tag.present; }
bool NfcScanner::isConnected() { return _connected; }

void NfcScanner::getUid(uint8_t* buf, uint8_t* len) {
    *len = _tag.uid_len;
    memcpy(buf, _tag.uid, _tag.uid_len);
}

String NfcScanner::getUidString() {
    if (_tag.uid_len == 0) return "none";
    static char cachedUid[26];  // 8 bytes * 3 chars + null
    static uint8_t cachedLen = 0;
    static uint8_t cachedBytes[NFC_UID_MAX_LEN];  // 8 bytes for ISO 15693
    if (_tag.uid_len == cachedLen && memcmp(_tag.uid, cachedBytes, cachedLen) == 0) {
        return String(cachedUid);
    }
    int pos = 0;
    for (uint8_t i = 0; i < _tag.uid_len; i++) {
        if (i > 0) cachedUid[pos++] = ':';
        pos += snprintf(cachedUid + pos, sizeof(cachedUid) - pos, "%02X", _tag.uid[i]);
    }
    cachedUid[pos] = '\0';
    cachedLen = _tag.uid_len;
    memcpy(cachedBytes, _tag.uid, _tag.uid_len);
    return String(cachedUid);
}

const TagData& NfcScanner::getTagData() { return _tagData; }
bool NfcScanner::hasTagData() { return _tagData.valid; }

// ==================== Diagnostics ====================

void NfcScanner::printStatus() {
    Serial.println("=== NFC ===");
    Serial.printf("  Connected: %s\n", _connected ? "YES" : "no");
    if (_connected) {
        const char* stateNames[] = {"IDLE", "LISTENING", "READING", "PRESENT"};
        uint8_t picoStatus = picoBridge.readStatus();
        Serial.printf("  State: %s (Pico I2C, INT=%d, pico_status=0x%02X)\n",
            stateNames[_state], NFC_PICO_INT_PIN, picoStatus);
        Serial.printf("  Tag: %s\n", _tag.present ? getUidString().c_str() : "none");
        if (_tag.present) {
            Serial.printf("  Last seen: %lums ago\n", millis() - _tag.last_seen);
            if (_tagData.valid) {
                Serial.printf("  Tag data: %d %s\n",
                    _tagData.type == TAG_MIFARE_CLASSIC ? _tagData.sectors_read : _tagData.pages_read,
                    _tagData.type == TAG_MIFARE_CLASSIC ? "sectors" : "pages");
            }
        }
    }
}

// ==================== Free Function API ====================

static unsigned long lastNfcPoll = 0;

void initNfc() {
    Serial.println("Initializing NFC reader...");
    nfcScanner.begin();
}

void pollNfc() {
    unsigned long now = millis();
    if (now - lastNfcPoll >= NFC_POLL_INTERVAL_MS) {
        lastNfcPoll = now;
        nfcScanner.poll();
    }
}
