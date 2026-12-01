// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 THE POOM

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Gen1a "magic" MIFARE Classic support.
 *
 * Gen1a cards answer a non-standard backdoor sequence that opens direct,
 * unauthenticated read/write of every block (including the UID block 0). The
 * sequence is a 7-bit 0x40 frame followed by an 8-bit 0x43 frame, each
 * answered by a 4-bit ACK (0x0A); after that, plain MIFARE read (0x30) and
 * write (0xA0) commands work with no Crypto1 authentication.
 *
 * These helpers drive the ST25R3916 directly through RFAL. The RF field must
 * already be on (poom_nfc_controller_start) and a card present.
 */

/* Run the gen1a backdoor unlock sequence. Returns true if both the 0x40 and
 * 0x43 frames were acknowledged (card is in backdoor mode). */
bool poom_nfc_magic_gen1a_unlock(void);

/* Read one 16-byte block over the gen1a backdoor (no auth). unlock() must have
 * succeeded since the card entered the field. */
bool poom_nfc_magic_gen1a_read_block(uint8_t block, uint8_t out_data[16]);

/* Write one 16-byte block over the gen1a backdoor (no auth). */
bool poom_nfc_magic_gen1a_write_block(uint8_t block, const uint8_t data[16]);

#ifdef __cplusplus
}
#endif
