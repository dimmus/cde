/*
 * CDE - Common Desktop Environment
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */
#ifndef _Dt_TermPrimUtf8_h
#define _Dt_TermPrimUtf8_h

#include <stddef.h>
#include <stdint.h>

#define DTTERM_UTF8_REPLACEMENT 0xfffd

/* Decode one Unicode scalar. Return its byte length (1..4), 0 for an
 * incomplete but still valid prefix, or -1 for a malformed prefix.
 * A caller handling malformed input can replace the first byte and rescan.
 * scalar may be NULL, and is written only after a successful decode.
 */
static inline int
_DtTermUtf8Decode(const unsigned char *bytes, size_t available,
	uint32_t *scalar)
{
    unsigned char lead;
    uint32_t value;
    int need;
    int i;

    if (available == 0)
	return 0;

    lead = bytes[0];
    if (lead < 0x80) {
	if (scalar)
	    *scalar = lead;
	return 1;
    }
    if (lead < 0xc2 || lead > 0xf4)
	return -1;
    if (lead < 0xe0) {
	need = 2;
	value = lead & 0x1f;
    } else if (lead < 0xf0) {
	need = 3;
	value = lead & 0x0f;
    } else {
	need = 4;
	value = lead & 0x07;
    }

    for (i = 1; i < need; i++) {
	unsigned char byte;

	if ((size_t) i >= available)
	    return 0;
	byte = bytes[i];
	if (byte < 0x80 || byte > 0xbf)
	    return -1;
	/* Reject overlongs, surrogates and values above U+10FFFF as soon
	 * as the second byte makes the prefix invalid.
	 */
	if (i == 1 && ((lead == 0xe0 && byte < 0xa0) ||
		(lead == 0xed && byte > 0x9f) ||
		(lead == 0xf0 && byte < 0x90) ||
		(lead == 0xf4 && byte > 0x8f)))
	    return -1;
	value = (value << 6) | (byte & 0x3f);
    }

    if (scalar)
	*scalar = value;
    return need;
}

#endif /* _Dt_TermPrimUtf8_h */
