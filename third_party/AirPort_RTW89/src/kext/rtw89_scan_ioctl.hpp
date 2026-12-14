// SPDX-License-Identifier: GPL-2.0
#ifndef RTW89_SCAN_IOCTL_HPP
#define RTW89_SCAN_IOCTL_HPP
#include <stddef.h>
#include <IOKit/80211/apple80211_ioctl.h>

/* Sequoia/Tahoe IO80211 uses _IOW/_IOWR with a 40-byte apple80211req.
 * The imported kernel headers encode 48 bytes in SIOCSA80211/SIOCGA80211.
 * Bridge scan operations (and CURRENT_NETWORK, which shares the 0x8e0 scan
 * result payload) for the 40-byte commands; leave association and every other
 * ioctl on their existing family path. */
static inline bool rtw89ScanSet40(unsigned long cmd, unsigned int type) {
    return cmd == 0x802869c8UL && (type == 10 || type == 86);
}
static inline bool rtw89ScanGet40(unsigned long cmd, unsigned int type) {
    return cmd == 0xc02869c9UL && (type == 11 || type == 103);
}

/* Host scan result payload on Sequoia/Tahoe (2272 = 0x8e0 bytes):
 * - 0x000..0x08b: identical to Ventura apple80211_scan_result
 * - 0x08c..0x88b: IE data (2048 bytes vs Ventura's 1024; we cap IEs at 1024)
 * - 0x8d0..0x8d7: uint64_t continuous-time timestamp (CLOCK_MONOTONIC_RAW ns) */
enum : size_t {
    kRtw89HostScanResultSize = 0x8e0,
    kRtw89HostScanResultTimestampOffset = 0x8d0,
};

static inline uint32_t rtw89ScanAgeMs(uint64_t nowNs, uint64_t lastSeenNs) {
    if (!lastSeenNs || nowNs <= lastSeenNs)
        return 0;
    const uint64_t ageMs = (nowNs - lastSeenNs) / 1000000ULL;
    return ageMs > 0x7fffffffULL ? 0x7fffffffU : static_cast<uint32_t>(ageMs);
}

static inline void rtw89EncodeHostScanResult(void *out, size_t len,
                                             const apple80211_scan_result *src,
                                             uint64_t timestampNs) {
    if (!out || !src || !len)
        return;
    uint8_t *dst = static_cast<uint8_t *>(out);
    const uint8_t *s = reinterpret_cast<const uint8_t *>(src);
    const size_t prefix = len < sizeof(*src) ? len : sizeof(*src);
    for (size_t i = 0; i < prefix; ++i)
        dst[i] = s[i];
    if (len >= kRtw89HostScanResultTimestampOffset + sizeof(uint64_t)) {
        for (unsigned i = 0; i < 8; ++i)
            dst[kRtw89HostScanResultTimestampOffset + i] =
                static_cast<uint8_t>(timestampNs >> (8 * i));
    }
}

/* The family may already have canonicalized the ioctl command, or delivered
 * its split SET callback. Identify these newer payloads independently of the
 * outer command word. Legacy SDK-sized requests keep their existing path. */
static inline bool rtw89HostScanLayout(unsigned type, size_t size) {
    return (type == 10 && size == 5528) || (type == 86 && size == 5352);
}

static inline uint32_t rtw89ScanWord(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Captured Sequoia/Tahoe layouts: single=5528 bytes, multiple=5352 bytes.
 * The latter has TEN 40-byte SSID entries, not the SDK's sixteen; its
 * scan_type is at 512 (0x200) and num_channels/channels are at 528/532 rather
 * than 752 and 768/772.
 * Normalize one distinct non-empty SSID; an accompanying wildcard must not
 * erase that target. Multiple distinct names retain wildcard scanning.
 * Preserve channel order up to the legacy native interface's existing capacity;
 * the upstream scan path uses the list to select channels without slicing. */
static inline bool rtw89DecodeHostScan(unsigned type, const void *data, size_t size,
                                      apple80211_scan_data &out) {
    if (!data) return false;
    const uint8_t *b = static_cast<const uint8_t *>(data);
    size_t scanTypeOffset, countOffset, channelOffset, ssidOffset;
    unsigned names = 1;
    uint32_t length = 0;
    if (type == 10 && (size == 5528 || size == sizeof(apple80211_scan_data))) {
        scanTypeOffset = 52; countOffset = 68; channelOffset = 72; ssidOffset = 20;
        length = rtw89ScanWord(b + 16);
        if (length > APPLE80211_MAX_SSID_LEN) return false;
    } else if (type == 86 &&
               (size == 5352 || size == sizeof(apple80211_scan_multiple_data))) {
        const unsigned capacity = size == 5352 ? 10 : 16;
        scanTypeOffset = size == 5352 ? 512 : offsetof(apple80211_scan_multiple_data, scan_type);
        countOffset = size == 5352 ? 528 : 768;
        channelOffset = countOffset + 4; ssidOffset = 20;
        names = rtw89ScanWord(b + 8);
        if (names > capacity) return false;
        bool distinctNames = false;
        for (unsigned i = 0; i < names; i++) {
            uint32_t candidateLen = rtw89ScanWord(b + 16 + i * 40);
            if (candidateLen > APPLE80211_MAX_SSID_LEN) return false;
            if (!candidateLen) continue; // wildcard accompanying one named probe
            size_t candidateOffset = 20 + i * 40;
            if (!length) {
                length = candidateLen; ssidOffset = candidateOffset;
            } else {
                bool same = candidateLen == length;
                for (uint32_t j = 0; same && j < length; j++)
                    if (b[ssidOffset+j] != b[candidateOffset+j]) same = false;
                if (!same) distinctNames = true;
            }
        }
        if (distinctNames) length = 0;
    } else return false;
    if (rtw89ScanWord(b) != APPLE80211_VERSION) return false;
    uint32_t channels = rtw89ScanWord(b + countOffset);
    if (channels > (size - channelOffset) / sizeof(apple80211_channel)) return false;
    out = {};
    out.version = APPLE80211_VERSION;
    out.bss_type = rtw89ScanWord(b + 4);
    out.ssid_len = length;
    for (uint32_t i = 0; i < length; i++) out.ssid[i] = b[ssidOffset + i];
    out.scan_type = rtw89ScanWord(b + scanTypeOffset);
    out.num_channels = channels < APPLE80211_MAX_CHANNELS ? channels : APPLE80211_MAX_CHANNELS;
    for (uint32_t i = 0; i < out.num_channels; i++) {
        const uint8_t *channel = b + channelOffset + i * sizeof(apple80211_channel);
        out.channels[i].version = rtw89ScanWord(channel);
        out.channels[i].channel = rtw89ScanWord(channel + 4);
        out.channels[i].flags = rtw89ScanWord(channel + 8);
    }
    return true;
}
#endif
