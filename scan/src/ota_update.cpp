// Firmware updates through nv_update (github.com/nuvoxel/nv-update): the
// manifest of the latest release of github.com/nuvoxel/scan, its signature,
// sha256, a gated restart and rollback if the new image never comes up healthy.
// Every check shows who signed the release; the label never blocks an install.
#include "ota_update.h"
#include <WiFi.h>
#include "nv_update.h"
#include "release_pubkey.h"
#include "tls_certs.h"
#include "display.h"

extern Display display;

static bool _inProgress = false;

static void onStatus(nv_update_state_t st, int pct, const char* msg, void*) {
    Serial.printf("[OTA] %s%s\n", msg, pct >= 0 ? "" : "");
    if (st == NV_UPDATE_DOWNLOADING || st == NV_UPDATE_RECEIVING) {
        static int lastPct = -10;
        if (pct >= lastPct + 10 || pct == 100) {
            lastPct = pct;
            char line[24];
            snprintf(line, sizeof(line), "%d%%", pct);
            display.showMessage("Updating...", line);
        }
    } else if (st == NV_UPDATE_RESTARTING) {
        display.showMessage("Update installed", "Restarting...");
    } else if (st == NV_UPDATE_ROLLING_BACK) {
        display.showMessage("Update failed", "Going back to the last version");
    }
}

// Healthy once the Scan has reached the network again after the update.
static bool onHealthy(void*) { return WiFi.isConnected(); }

void otaBegin() {
    nv_update_config_t cfg = {};
    cfg.release_base = OTA_RELEASE_BASE;
    cfg.image = OTA_IMAGE_ID;
    cfg.official_pubkey_pem = NUVOXEL_RELEASE_PUBKEY;
    cfg.health_timeout_s = 180;
    cfg.running_version = FW_VERSION;
    cfg.ca_pem = NUVOXEL_ROOT_CA;
    cfg.status = onStatus;
    cfg.healthy = onHealthy;
    nv_update_init(&cfg);
    Serial.printf("[OTA] %s %s, partition %s (%s)\n", OTA_IMAGE_ID, FW_VERSION,
        nv_update_running_partition(), nv_update_image_state());
}

void otaLoop() {}

bool otaInProgress() { return _inProgress || nv_update_in_progress(); }

void otaCheckNow() {
    if (!WiFi.isConnected()) {
        Serial.println("[OTA] No WiFi");
        display.showMessage("No Connection", "WiFi required");
        return;
    }
    _inProgress = true;
    nv_release_t rel;
    nv_update_err_t err = {};
    if (!nv_update_check(nullptr, &rel, &err)) {
        Serial.printf("[OTA] Check failed (%s): %s\n", err.code, err.msg);
        display.showMessage("Update check failed", err.msg);
        _inProgress = false;
        return;
    }
    Serial.printf("[OTA] Latest %s (%s), running %s\n", rel.version, rel.label, FW_VERSION);
    if (!rel.newer) {
        display.showMessage("Up to date", FW_VERSION);
        _inProgress = false;
        return;
    }
    char line[64];
    snprintf(line, sizeof(line), "%s, %s", rel.version, rel.label);
    display.showMessage("Installing update", line);
    if (!nv_update_install(&rel, true, &err)) {
        Serial.printf("[OTA] Install failed (%s): %s\n", err.code, err.msg);
        display.showMessage("Update failed", err.msg);
    }
    _inProgress = false;
}
