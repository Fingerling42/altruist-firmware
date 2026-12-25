#ifndef ALTRUIST_TRANSPORT_FRAME_H
#define ALTRUIST_TRANSPORT_FRAME_H

/*
 * SINGLE / FRAGMENT framing shared by the Meshtastic v1 and MeshCore v1 transports
 * (connectivity-protocol/transport/meshtastic/v1.md §7–9, transport/meshcore/v1.md §6–8).
 * The layout is identical; only the size limits differ, so each transport passes its own.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TRANSPORT_CTRL_SINGLE 0x01
#define TRANSPORT_CTRL_FRAGMENT 0x41
#define TRANSPORT_MESSAGE_ID_LEN 6u
#define TRANSPORT_FRAGMENT_HEADER_LEN 8u
#define TRANSPORT_DESCRIPTOR_MAX_FRAGMENTS 16u

typedef struct {
	size_t single_max_bytes;
	size_t fragment_body_bytes;
	uint8_t max_fragments;
} TransportFrameLimits;

/* 0 = too large / empty. 1 = use SINGLE. 2..max_fragments = FRAGMENT count. */
uint8_t transportFragmentCount(const TransportFrameLimits *limits, size_t payload_len);

bool transportMessageId(const uint8_t *payload, size_t payload_len, uint8_t id_out[TRANSPORT_MESSAGE_ID_LEN]);

size_t transportEncodeSingle(const TransportFrameLimits *limits, const uint8_t *payload, size_t payload_len,
			     uint8_t *out, size_t out_cap);

size_t transportEncodeFragment(const TransportFrameLimits *limits, const uint8_t *payload, size_t payload_len,
			       const uint8_t id[TRANSPORT_MESSAGE_ID_LEN], uint8_t index, uint8_t count, uint8_t *out,
			       size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif
