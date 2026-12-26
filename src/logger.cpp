#include "logger.h"

#include <Arduino.h>
#include <SD_MMC.h>
#include <esp_rom_crc.h>
#include <ff.h>

#include <atomic>

#include "cloud.h"
#include "config.h"

namespace logger {

namespace {

constexpr const char* DIR = "/rowing";
constexpr int QUEUE_LEN = 256;
constexpr int MAX_LINE_LEN = 240;
constexpr uint32_t FLUSH_MS = 2000;

enum class Kind : uint8_t { Line, Start, End, Sync };

struct Msg {
    Kind kind;
    Stream stream;
    int16_t session;
    union {
        char text[MAX_LINE_LEN];
        session_sync::Intent intent;
    };
};

const char* const SUFFIX[] = {"strokes", "seconds", "laps", "info", "oars", "oarlive", "oardiag", "imu"};
const char* const HEADER[] = {
    "elapsed_s,stroke,rate_spm,interval_s,drive_s,recovery_s,ratio,split_s,speed_mps,dps_m,"
    "distance_m,peak_decel_g,check_mg,bounce_mg,lat,lon,t_s,rescued,split3_s\n",
    "elapsed_s,utc,lat,lon,speed_mps,split_s,distance_m,rate_spm,hdop,sats,battery_pct,hr_bpm,"
    "heap_free_b,heap_largest_b,hr_state,oars_online,ble_scanning,ble_adverts,ble_retained,"
    "ble_errors,ble_last_rc,ble_refreshes,ble_resets,hr_cancels\n",
    "lap,elapsed_s,lap_time_s,lap_distance_m,avg_split_s,avg_rate_spm,strokes,avg_hr_bpm,max_hr_bpm\n",
    "key,value\n",
    "t_s,seat,stick,catch_t_s,finish_t_s,catch_offset_ms,finish_offset_ms,catch_deg,finish_deg,arc_deg,drive_s,"
    "recovery_s,rssi,battery_pct,feather_deg,feather_ms,square_ms,drive_tilt_deg,recovery_tilt_deg,"
    "stick_zeroed,stick_auto_zero,side,paired\n",
    "t_s,seat,angle_deg,feather_deg,tilt_deg,stick,side,paired\n",
    "t_s,seat,stick,side,step,attempt,event,imu_ms,angle_ms,flags,axis,up_x,up_y,up_z,shaft_x,shaft_y,shaft_z,"
    "raw_kind,raw_x,raw_y,raw_z,sweep_deg,feather_deg,tilt_deg,ref_turn_deg,axis_tilt_deg,blade_cm,grip_cm,"
    "samples,result,check,zeroed\n",
    "t_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,surge_g,threshold_g,catch,gps_mps,surge_lin_g,vert_g,finish,sway_lin_g,roll_deg,yaw_deg\n",
};
static_assert(sizeof(SUFFIX) / sizeof(SUFFIX[0]) == (int)Stream::Count, "one suffix per stream");
static_assert(sizeof(HEADER) / sizeof(HEADER[0]) == (int)Stream::Count, "one header per stream");

QueueHandle_t queue = nullptr;
bool sdOk = false;
std::atomic<bool> open{false};
std::atomic<unsigned> pendingEnds{0};
std::atomic<bool> rawOn{false};
std::atomic<int> session{-1};
std::atomic<uint32_t> drops{0};
std::atomic<bool> diagError{false};
std::atomic<uint32_t> syncAsked{0}, syncDone{0};
int nextSession = 1;
char pendingLabel[25] = "";

File files[(int)Stream::Count];

bool labelChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-';
}

int scanNextSession() {
    int maxSeen = 0;
    File dir = SD_MMC.open(DIR);
    if (!dir) return 1;
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
        const char* name = f.name();
        const char* base = strrchr(name, '/');
        base = base ? base + 1 : name;
        int n = 0;
        if (sscanf(base, "S%d_", &n) == 1 && n > maxSeen) maxSeen = n;
        f.close();
    }
    dir.close();
    return maxSeen + 1;
}

void openFile(int sessionNo, Stream s, const char* label) {
    char path[96];
    if (label && label[0])
        snprintf(path, sizeof(path), "%s/S%04d_%s_%s.csv", DIR, sessionNo, label, SUFFIX[(int)s]);
    else
        snprintf(path, sizeof(path), "%s/S%04d_%s.csv", DIR, sessionNo, SUFFIX[(int)s]);
    files[(int)s] = SD_MMC.open(path, FILE_WRITE, true);
    auto& file = files[(int)s];
    if ((!file || file.print(HEADER[(int)s]) != strlen(HEADER[(int)s])) && s == Stream::OarDiag)
        diagError = true;
}

void closeAll() {
    for (auto& f : files) {
        if (f) {
            f.flush();
            f.close();
        }
    }
}

void task(void*) {
    Msg msg;
    uint32_t lastFlush = millis();
    int current = -1;
    char label[32] = "";
    for (;;) {
        if (xQueueReceive(queue, &msg, pdMS_TO_TICKS(500)) == pdTRUE) {
            switch (msg.kind) {
                case Kind::Start:
                    closeAll();
                    diagError = false;
                    current = msg.session;
                    strlcpy(label, msg.text, sizeof(label));
                    for (int i = 0; i < (int)Stream::Oars; i++) openFile(current, (Stream)i, label);
                    break;
                case Kind::End: {
                    bool complete = current == msg.session && files[(int)Stream::Info] && files[(int)Stream::Raw];
                    closeAll();
                    current = -1;
                    label[0] = '\0';
                    if (msg.intent.recording[0]) cloud::recordingClosed(msg.session, msg.intent, complete);
                    pendingEnds--;
                    break;
                }
                case Kind::Sync:
                    for (auto& f : files)
                        if (f) f.flush();
                    syncDone++;
                    break;
                case Kind::Line: {
                    if (current < 0) break;
                    File& f = files[(int)msg.stream];
                    if (!f && msg.stream >= Stream::Oars) openFile(current, msg.stream, label);
                    if (f && f.print(msg.text) != strlen(msg.text) && msg.stream == Stream::OarDiag)
                        diagError = true;
                    break;
                }
            }
        }
        if (millis() - lastFlush > FLUSH_MS) {
            for (auto& f : files)
                if (f) f.flush();
            lastFlush = millis();
        }
    }
}

bool enqueue(const Msg& m, TickType_t wait) {
    if (!queue) return false;
    if (xQueueSend(queue, &m, wait) != pdTRUE) {
        drops++;
        return false;
    }
    return true;
}

}  // namespace

bool begin() {
    // The esp32p4 dev-board variant drives LDO channel 4 for the slot; OpenRowCoach powers it itself.
    SD_MMC.setPowerChannel(-1);
    SD_MMC.setPins(cfg::SD_CLK_PIN, cfg::SD_CMD_PIN, cfg::SD_D0_PIN, cfg::SD_D1_PIN, cfg::SD_D2_PIN,
                   cfg::SD_D3_PIN);
    // One file per stream stays open during a session, plus room for map loading and downloads.
    sdOk = SD_MMC.begin("/sdcard", false, false, cfg::SD_FREQ_KHZ, (int)Stream::Count + 4);
    if (sdOk) {
        if (!SD_MMC.exists(DIR)) SD_MMC.mkdir(DIR);
        nextSession = scanNextSession();
        Serial.printf("[log] SD ok, %llu MB, %llu MB used, next session %d\n",
                      SD_MMC.cardSize() / (1024ULL * 1024ULL), SD_MMC.usedBytes() / (1024ULL * 1024ULL),
                      nextSession);
    } else {
        Serial.println("[log] no SD card");
    }
    queue = xQueueCreate(QUEUE_LEN, sizeof(Msg));
    xTaskCreatePinnedToCore(task, "logger", 6144, nullptr, 2, nullptr, 0);
    return sdOk;
}

bool sdReady() { return sdOk; }

void setSessionLabel(const char* name, bool race) {
    pendingLabel[0] = '\0';
    if (!name || !name[0]) return;
    size_t k = 0;
    bool gap = false;
    for (const char* p = name; *p && k < 19; p++) {
        if (labelChar(*p)) {
            if (gap && k && k < 19) pendingLabel[k++] = '_';
            if (k < 19) pendingLabel[k++] = *p;
            gap = false;
        } else {
            gap = true;
        }
    }
    if (!k) return;
    if (race) memcpy(pendingLabel + k, "_race", 6);
    else pendingLabel[k] = '\0';
}

int startSession() {
    if (open) endSession();
    char label[32];
    strlcpy(label, pendingLabel, sizeof(label));
    pendingLabel[0] = '\0';
    if (!sdOk) return -1;
    Msg m{};
    m.kind = Kind::Start;
    m.session = (int16_t)nextSession;
    strlcpy(m.text, label, sizeof(m.text));
    if (!enqueue(m, pdMS_TO_TICKS(100))) return -1;
    session = nextSession++;
    open = true;
    return session;
}

void endSession(const session_sync::Intent& intent) {
    if (!open) return;
    pendingEnds++;
    open = false;
    Msg m{};
    m.kind = Kind::End;
    m.session = (int16_t)session.load();
    m.intent = intent;
    if (!enqueue(m, pdMS_TO_TICKS(100))) pendingEnds--;
}

bool sessionOpen() { return open; }
bool closing() { return pendingEnds != 0; }
int sessionNumber() { return session; }

void setRawEnabled(bool on) { rawOn = on; }
bool rawActive() { return open && rawOn; }

void write(Stream s, const char* line) {
    if (!open) return;
    Msg m;
    m.kind = Kind::Line;
    m.stream = s;
    m.session = 0;
    if (strlcpy(m.text, line, sizeof(m.text)) >= sizeof(m.text) && s == Stream::OarDiag) {
        diagError = true;
        return;
    }
    if (!enqueue(m, 0) && s == Stream::OarDiag) diagError = true;
}

uint32_t dropped() { return drops; }
bool diagnosticError() { return diagError; }

bool flushAll(uint32_t timeoutMs) {
    if (!queue || !sdOk) return true;
    Msg m{};
    m.kind = Kind::Sync;
    uint32_t want = ++syncAsked;
    // The queue is first in, first out: everything written before this call, and the end of the session, is
    // handled before the task gets to this message.
    if (xQueueSend(queue, &m, pdMS_TO_TICKS(timeoutMs)) != pdTRUE) return false;
    for (uint32_t t0 = millis(); (int32_t)(syncDone.load() - want) < 0; vTaskDelay(pdMS_TO_TICKS(5)))
        if (millis() - t0 > timeoutMs) return false;
    return true;
}

bool formatCard(Print& out) {
    if (!sdOk || open) {
        out.println("[format] needs a mounted card and no open session");
        return false;
    }
    // SD_MMC registers the card as FatFs drive 0; make sure that is really this volume.
    FATFS* fs = nullptr;
    DWORD freeClusters = 0;
    if (f_getfree("0:", &freeClusters, &fs) != FR_OK || !fs ||
        (uint64_t)(fs->n_fatent - 2) * fs->csize * 512 != SD_MMC.totalBytes()) {
        out.println("[format] drive 0: is not the SD card, aborting");
        return false;
    }
    constexpr UINT WORK_LEN = 32768;
    void* work = malloc(WORK_LEN);
    if (!work) return false;
    // No partition number in the path, so f_mkfs writes a new MBR with a single partition.
    const MKFS_PARM opt = {FM_FAT32, 0, 0, 0, 32768};
    out.printf("[format] formatting %llu MB card as FAT32...\n", SD_MMC.cardSize() / (1024ULL * 1024ULL));
    FRESULT r = f_mkfs("0:", &opt, work, WORK_LEN);
    free(work);
    out.printf("[format] %s (FatFs result %d)\n", r == FR_OK ? "done" : "failed", (int)r);
    return r == FR_OK;
}

void listDir(Print& out, const char* path, int headLines) {
    File dir = SD_MMC.open(path);
    if (!dir) return;
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
        out.printf("[files] %-24s %10lu bytes\n", f.name(), (unsigned long)f.size());
        for (int i = 0; i < headLines && f.available(); i++) {
            String line = f.readStringUntil('\n');
            out.printf("          %s\n", line.c_str());
        }
        f.close();
    }
    dir.close();
}

void listFiles(Print& out, int headLines) {
    if (!sdOk) {
        out.println("[files] no SD card");
        return;
    }
    out.printf("[files] %llu of %llu MB used\n", SD_MMC.usedBytes() / (1024ULL * 1024ULL),
               SD_MMC.totalBytes() / (1024ULL * 1024ULL));
    listDir(out, DIR, headLines);
    if (SD_MMC.exists("/map")) listDir(out, "/map", 0);
    // So a reader knows the list is complete without having to wait for silence.
    out.println("[files] end");
}

// Creates every parent directory of `path` (which starts with '/').
void makeParentDirs(const char* path) {
    char buf[96];
    strlcpy(buf, path, sizeof(buf));
    for (char* p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        if (!SD_MMC.exists(buf)) SD_MMC.mkdir(buf);
        *p = '/';
    }
}

bool receiveFile(::Stream& in, const char* path, uint32_t size, uint32_t expectCrc, Print& out) {
    // Transfer is chunked: the sender waits for an ACK byte after each chunk so no
    // more than CHUNK bytes are ever in flight. This keeps the USB CDC receive
    // buffer from overflowing on big files. CHUNK must stay under that buffer.
    constexpr size_t CHUNK = 240;
    constexpr uint8_t ACK = 0x06;
    if (!sdOk) {
        out.println("[upload] ERR no SD card");
        return false;
    }
    if (open) {
        out.println("[upload] ERR session open");
        return false;
    }
    makeParentDirs(path);
    File f = SD_MMC.open(path, FILE_WRITE, true);
    if (!f) {
        out.println("[upload] ERR cannot create file");
        return false;
    }
    in.setTimeout(2000);
    out.println("[upload] READY");

    static uint8_t chunk[CHUNK];
    uint32_t received = 0, crc = 0;
    bool ok = true;
    while (received < size) {
        size_t want = min((size_t)(size - received), CHUNK);
        size_t got = 0;
        uint32_t lastMs = millis();
        while (got < want) {
            size_t n = in.readBytes(chunk + got, want - got);
            got += n;
            if (n == 0 && millis() - lastMs > 3000) break;  // sender stalled
            if (n) lastMs = millis();
        }
        if (got != want) {
            ok = false;
            break;
        }
        if (f.write(chunk, got) != got) {
            out.println("[upload] ERR write failed (card full?)");
            f.close();
            return false;
        }
        crc = esp_rom_crc32_le(crc, chunk, got);
        received += got;
        in.write(ACK);
    }
    f.close();
    if (!ok || received != size) {
        out.printf("[upload] ERR got %lu of %lu bytes\n", (unsigned long)received, (unsigned long)size);
        return false;
    }
    if (crc != expectCrc) {
        out.printf("[upload] ERR crc %08lx expected %08lx\n", (unsigned long)crc, (unsigned long)expectCrc);
        return false;
    }
    out.printf("[upload] OK %s %lu bytes\n", path, (unsigned long)size);
    return true;
}

bool sendFile(::Stream& io, const char* path) {
    // The host asks for each chunk: 'N' next, 'R' resend the last one, 'Q' done. Every chunk is
    // followed by its CRC32 (little endian), so bytes the USB link drops are caught and re-sent.
    constexpr size_t CHUNK = 4096;
    constexpr uint32_t IDLE_MS = 10000;
    if (!sdOk) {
        io.println("[fetch] ERR no SD card");
        return false;
    }
    if (open) {
        io.println("[fetch] ERR session open");
        return false;
    }
    File f = SD_MMC.open(path, FILE_READ);
    if (!f || f.isDirectory()) {
        io.printf("[fetch] ERR cannot open %s\n", path);
        return false;
    }
    static uint8_t buf[CHUNK];
    size_t len = 0;
    uint32_t sent = 0, total = (uint32_t)f.size();
    io.printf("[fetch] SIZE %lu\n", (unsigned long)total);
    uint32_t lastMs = millis();
    while (millis() - lastMs < IDLE_MS) {
        int c = io.read();
        if (c < 0) {
            delay(1);
            continue;
        }
        lastMs = millis();
        if (c == 'Q') break;
        if (c == 'N') {
            len = f.read(buf, CHUNK);
            sent += len;
        } else if (c != 'R') {
            continue;
        }
        uint32_t crc = esp_rom_crc32_le(0, buf, len);
        const uint8_t* p = buf;
        size_t left = len;
        while (left) {
            size_t n = io.write(p, left);
            p += n;
            left -= n;
            if (!n) delay(1);
        }
        io.write((const uint8_t*)&crc, sizeof(crc));
        io.flush();
    }
    f.close();
    return sent == total;
}

}  // namespace logger
