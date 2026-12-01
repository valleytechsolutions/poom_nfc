// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 THE POOM

/* ISO 15693 / NFC-V (VICC) reader support.
 *
 * The POOM's ST25R3916 already polls NFC-V during discovery; this module adds
 * a full inventory + block dump so ISO 15693 tags (ICODE SLIX, Tag-it, ST
 * M24LR, EM4233, ...) can be read and shown on screen, matching the Flipper /
 * Momentum "NFC-V" card support.
 *
 * Intended for authorized testing and development only.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ISO 15693 addresses up to 256 blocks of up to 32 bytes. Almost every real
 * tag uses 4-byte blocks; we store up to 8 bytes/block to stay bounded while
 * covering the common families, and flag truncation if a tag is wider. */
#define POOM_NFCV_MAX_BLOCKS      256U
#define POOM_NFCV_STORED_BLOCK_SZ 8U
#define POOM_NFCV_UID_LEN         8U

typedef struct
{
    bool present;                 /* An NFC-V tag was selected.                */
    uint8_t uid[POOM_NFCV_UID_LEN]; /* UID, MSB first as returned by inventory. */
    uint8_t dsfid;                /* Data Storage Format ID (0 if unknown).    */
    uint8_t afi;                  /* Application Family ID (0 if unknown).     */
    bool has_sysinfo;             /* GET_SYSTEM_INFO succeeded.                */
    uint16_t block_count;         /* Blocks reported/discovered.               */
    uint8_t block_size;           /* Bytes/block actually read (<= stored).    */
    uint8_t reported_block_size;  /* Raw block size reported by the tag.       */
    bool block_truncated;         /* reported_block_size > POOM_NFCV_STORED_BLOCK_SZ */
    uint16_t blocks_read;         /* Count of successfully read blocks.        */
    uint8_t blocks[POOM_NFCV_MAX_BLOCKS][POOM_NFCV_STORED_BLOCK_SZ];
    bool block_ok[POOM_NFCV_MAX_BLOCKS];
} poom_nfc_nfcv_card_t;

/**
 * @brief Predicate used to stop a long read between RF exchanges.
 * @param[in] user_ctx Opaque caller context.
 * @return true when the read should stop.
 */
typedef bool (*poom_nfc_nfcv_cancel_cb_t)(void* user_ctx);

/**
 * @brief Optional per-block progress callback.
 * @param[in] completed Blocks processed so far.
 * @param[in] total Best-known total (0 when unknown).
 * @param[in] user_ctx Opaque caller context.
 */
typedef void (*poom_nfc_nfcv_progress_cb_t)(uint16_t completed,
                                             uint16_t total,
                                             void* user_ctx);

/**
 * @brief Run one discovery pass for an NFC-V tag and, if found, read its
 *        inventory, system info and all blocks.
 *
 * The reader technology is forced to NFC-V for the attempt and restored
 * afterwards. The RF field is always deactivated before returning, so the
 * caller may invoke this repeatedly in a present-a-tag loop.
 *
 * @param[out] out Result (zeroed on entry); out->present is the overall gate.
 * @param[in] timeout_ms Discovery timeout for the single pass.
 * @param[in] cancel_cb Optional cancel predicate checked between blocks.
 * @param[in] progress_cb Optional progress callback.
 * @param[in] user_ctx Context passed to both callbacks.
 * @return true when an NFC-V tag was selected (blocks may be partial).
 */
bool poom_nfc_nfcv_read(poom_nfc_nfcv_card_t* out,
                        uint32_t timeout_ms,
                        poom_nfc_nfcv_cancel_cb_t cancel_cb,
                        poom_nfc_nfcv_progress_cb_t progress_cb,
                        void* user_ctx);

#ifdef __cplusplus
}
#endif
