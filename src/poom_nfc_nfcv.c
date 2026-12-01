// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 THE POOM

#include <stdio.h>
#include <string.h>

#include "rfal_nfc.h"
#include "rfal_nfcv.h"

#include "esp_err.h"
#include "sd_card.h"

#include "poom_nfc_core.h"
#include "poom_nfc_reader.h"
#include "poom_nfc_nfcv.h"

/* ISO 15693 GET_SYSTEM_INFORMATION response "information flags" bits. */
#define NFCV_SYSINFO_FLAG_DSFID   0x01U
#define NFCV_SYSINFO_FLAG_AFI     0x02U
#define NFCV_SYSINFO_FLAG_MEMSIZE 0x04U
#define NFCV_SYSINFO_FLAG_ICREF   0x08U

/* Parse a GET_SYSTEM_INFORMATION response into the card struct.
 * Layout (on success): [RES_FLAGS][INFO_FLAGS][UID 8][optional DSFID][optional
 * AFI][optional mem-size: blocks-1, size-1][optional IC ref]. rcvLen counts
 * every received byte including RES_FLAGS. */
static void nfcv_parse_sysinfo_(poom_nfc_nfcv_card_t* c,
                                const uint8_t* rx,
                                uint16_t rcvLen)
{
    if ((rx == NULL) || (rcvLen < 10U))
    {
        return;
    }
    /* Error response: bit0 of RES_FLAGS set. */
    if ((rx[0] & 0x01U) != 0U)
    {
        return;
    }

    uint8_t info = rx[1];
    uint16_t idx = 2U + RFAL_NFCV_UID_LEN; /* skip RES_FLAGS, INFO_FLAGS, UID */

    if ((info & NFCV_SYSINFO_FLAG_DSFID) != 0U)
    {
        if (idx >= rcvLen) { return; }
        c->dsfid = rx[idx++];
    }
    if ((info & NFCV_SYSINFO_FLAG_AFI) != 0U)
    {
        if (idx >= rcvLen) { return; }
        c->afi = rx[idx++];
    }
    if ((info & NFCV_SYSINFO_FLAG_MEMSIZE) != 0U)
    {
        if ((idx + 1U) >= rcvLen) { return; }
        uint16_t nblocks = (uint16_t)rx[idx] + 1U;       /* "number of blocks - 1" */
        uint8_t bsize = (uint8_t)((rx[idx + 1U] & 0x1FU) + 1U); /* "block size - 1" */
        idx += 2U;
        if (nblocks > POOM_NFCV_MAX_BLOCKS)
        {
            nblocks = POOM_NFCV_MAX_BLOCKS;
        }
        c->block_count = nblocks;
        c->reported_block_size = bsize;
        c->has_sysinfo = true;
    }
}

bool poom_nfc_nfcv_read(poom_nfc_nfcv_card_t* out,
                        uint32_t timeout_ms,
                        poom_nfc_nfcv_cancel_cb_t cancel_cb,
                        poom_nfc_nfcv_progress_cb_t progress_cb,
                        void* user_ctx)
{
    if (out == NULL)
    {
        return false;
    }
    memset(out, 0, sizeof(*out));

#if !RFAL_FEATURE_NFCV
    (void)timeout_ms;
    (void)cancel_cb;
    (void)progress_cb;
    (void)user_ctx;
    printf("  nfcv: RFAL NFC-V feature not compiled\r\n");
    return false;
#else
    if (!poom_nfc_core_init())
    {
        return false;
    }

    poom_nfc_reader_tech_t prev = poom_nfc_reader_get_technology();
    poom_nfc_reader_set_technology(POOM_NFC_READER_TECH_V);

    rfalNfcDevice* dev = NULL;
    bool got = poom_nfc_reader_scan_once(&dev, timeout_ms);

    if (got && (dev != NULL) && (dev->type == RFAL_NFC_LISTEN_TYPE_NFCV))
    {
        const rfalNfcvListenDevice* vdev = &dev->dev.nfcv;
        const uint8_t* uid = vdev->InvRes.UID;
        uint8_t reqFlag = RFAL_NFCV_REQ_FLAG_DEFAULT;

        memcpy(out->uid, uid, POOM_NFCV_UID_LEN);
        out->dsfid = vdev->InvRes.DSFID;
        out->present = true;

        /* Best-effort system info for memory geometry (many tags omit it). */
        {
            uint8_t srx[32];
            uint16_t srcv = 0;
            ReturnCode se = rfalNfcvPollerGetSystemInformation(
                reqFlag, uid, srx, (uint16_t)sizeof(srx), &srcv);
            if (se == RFAL_ERR_NONE)
            {
                nfcv_parse_sysinfo_(out, srx, srcv);
            }
        }

        uint16_t planned = out->has_sysinfo ? out->block_count : POOM_NFCV_MAX_BLOCKS;
        if (planned > POOM_NFCV_MAX_BLOCKS)
        {
            planned = POOM_NFCV_MAX_BLOCKS;
        }

        for (uint16_t b = 0; b < planned; b++)
        {
            if ((cancel_cb != NULL) && cancel_cb(user_ctx))
            {
                break;
            }

            uint8_t rxBuf[1U + RFAL_NFCV_MAX_BLOCK_LEN + RFAL_CRC_LEN];
            uint16_t rcvLen = 0;
            ReturnCode err = rfalNfcvPollerReadSingleBlock(
                reqFlag, uid, (uint8_t)b, rxBuf, (uint16_t)sizeof(rxBuf), &rcvLen);

            /* rxBuf[0] = response flags; block data follows. */
            if ((err != RFAL_ERR_NONE) || (rcvLen < 2U) || ((rxBuf[0] & 0x01U) != 0U))
            {
                /* When we had no reported count, the first failing block marks
                 * the end of memory; otherwise record the gap and keep going. */
                if (!out->has_sysinfo)
                {
                    break;
                }
                out->block_ok[b] = false;
                if (progress_cb != NULL)
                {
                    progress_cb((uint16_t)(b + 1U), planned, user_ctx);
                }
                continue;
            }

            uint16_t data_len = rcvLen - 1U; /* strip response-flags byte */
            if (out->block_size == 0U)
            {
                out->reported_block_size =
                    (out->reported_block_size != 0U) ? out->reported_block_size
                                                     : (uint8_t)data_len;
                out->block_size = (data_len > POOM_NFCV_STORED_BLOCK_SZ)
                                      ? POOM_NFCV_STORED_BLOCK_SZ
                                      : (uint8_t)data_len;
                if (data_len > POOM_NFCV_STORED_BLOCK_SZ)
                {
                    out->block_truncated = true;
                }
            }

            uint16_t copy = data_len;
            if (copy > out->block_size)
            {
                copy = out->block_size;
            }
            memcpy(out->blocks[b], &rxBuf[1], copy);
            out->block_ok[b] = true;
            out->blocks_read++;

            if (b >= out->block_count)
            {
                out->block_count = (uint16_t)(b + 1U);
            }

            if (progress_cb != NULL)
            {
                progress_cb((uint16_t)(b + 1U), planned, user_ctx);
            }
        }

        if (out->block_count == 0U)
        {
            out->block_count = out->blocks_read;
        }
    }

    rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_IDLE);
    rfalFieldOff();
    poom_nfc_reader_set_technology(prev);

    return out->present;
#endif /* RFAL_FEATURE_NFCV */
}

/* Upper-case hex (no separators) of n bytes into dst. */
static void nfcv_hex_(char* dst, size_t dst_sz, const uint8_t* src, uint16_t n)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (uint16_t i = 0U; (i < n) && ((o + 2U) < dst_sz); i++)
    {
        dst[o++] = hx[(src[i] >> 4) & 0x0FU];
        dst[o++] = hx[src[i] & 0x0FU];
    }
    dst[o] = '\0';
}

bool poom_nfc_nfcv_save_dump(const poom_nfc_nfcv_card_t* card,
                             const char* out_dir,
                             char* out_path,
                             size_t out_path_len)
{
    if ((card == NULL) || !card->present)
    {
        return false;
    }
    if (out_dir == NULL)
    {
        out_dir = "/nfc";
    }

    if (sd_card_is_not_mounted() && (sd_card_mount() != ESP_OK))
    {
        printf("  nfcv save: SD mount failed\r\n");
        return false;
    }

    char uid_hex[2U * POOM_NFCV_UID_LEN + 1U];
    nfcv_hex_(uid_hex, sizeof(uid_hex), card->uid, POOM_NFCV_UID_LEN);

    char path[96];
    (void)snprintf(path, sizeof(path), "%s/NfcV_%s.nfc", out_dir, uid_hex);

    char hdr[192];
    (void)snprintf(hdr, sizeof(hdr),
                   "# POOM NFC-V (ISO 15693) dump\n"
                   "Device type: ISO15693-3\n"
                   "UID: %s\n"
                   "DSFID: %02X\n"
                   "AFI: %02X\n"
                   "Block Count: %u\n"
                   "Block Size: %u\n",
                   uid_hex, (unsigned)card->dsfid, (unsigned)card->afi,
                   (unsigned)card->block_count, (unsigned)card->block_size);

    if (sd_card_write_file(path, hdr) != ESP_OK)
    {
        printf("  nfcv save: write header failed\r\n");
        return false;
    }

    for (uint16_t b = 0U; b < card->block_count; b++)
    {
        char line[64];
        if (card->block_ok[b])
        {
            char bh[2U * POOM_NFCV_STORED_BLOCK_SZ + 1U];
            nfcv_hex_(bh, sizeof(bh), card->blocks[b], card->block_size);
            (void)snprintf(line, sizeof(line), "Block %u: %s\n", (unsigned)b, bh);
        }
        else
        {
            (void)snprintf(line, sizeof(line), "Block %u: ??\n", (unsigned)b);
        }
        if (sd_card_append_to_file(path, line) != ESP_OK)
        {
            printf("  nfcv save: append block %u failed\r\n", (unsigned)b);
            return false;
        }
    }

    if ((out_path != NULL) && (out_path_len > 0U))
    {
        (void)snprintf(out_path, out_path_len, "%s", path);
    }
    printf("  nfcv save: wrote %s\r\n", path);
    return true;
}
