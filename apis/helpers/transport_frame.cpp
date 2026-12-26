#include "transport_frame.h"

#include <mbedtls/md.h>
#include <string.h>

static bool validLimits(const TransportFrameLimits *limits)
{
	return limits && limits->single_max_bytes > 0 && limits->fragment_body_bytes > 0 && limits->max_fragments >= 2 &&
	       limits->max_fragments <= TRANSPORT_DESCRIPTOR_MAX_FRAGMENTS;
}

uint8_t transportFragmentCount(const TransportFrameLimits *limits, size_t payload_len)
{
	if (!validLimits(limits) || payload_len == 0) {
		return 0;
	}
	if (payload_len <= limits->single_max_bytes) {
		return 1;
	}
	const size_t count = (payload_len + limits->fragment_body_bytes - 1) / limits->fragment_body_bytes;
	if (count < 2 || count > limits->max_fragments) {
		return 0;
	}
	return static_cast<uint8_t>(count);
}

bool transportMessageId(const uint8_t *payload, size_t payload_len, uint8_t id_out[TRANSPORT_MESSAGE_ID_LEN])
{
	if (!payload || payload_len == 0 || !id_out) {
		return false;
	}
	uint8_t digest[32];
	const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
	if (!info || mbedtls_md(info, payload, payload_len, digest) != 0) {
		return false;
	}
	memcpy(id_out, digest, TRANSPORT_MESSAGE_ID_LEN);
	return true;
}

size_t transportEncodeSingle(const TransportFrameLimits *limits, const uint8_t *payload, size_t payload_len,
			     uint8_t *out, size_t out_cap)
{
	if (!validLimits(limits) || !payload || !out || payload_len < 1 || payload_len > limits->single_max_bytes) {
		return 0;
	}
	const size_t need = 1 + payload_len;
	if (out_cap < need) {
		return 0;
	}
	out[0] = TRANSPORT_CTRL_SINGLE;
	memcpy(out + 1, payload, payload_len);
	return need;
}

size_t transportEncodeFragment(const TransportFrameLimits *limits, const uint8_t *payload, size_t payload_len,
			       const uint8_t id[TRANSPORT_MESSAGE_ID_LEN], uint8_t index, uint8_t count, uint8_t *out,
			       size_t out_cap)
{
	if (!validLimits(limits) || !payload || !id || !out || count < 2 || count > limits->max_fragments ||
	    index >= count || transportFragmentCount(limits, payload_len) != count) {
		return 0;
	}
	const size_t offset = static_cast<size_t>(index) * limits->fragment_body_bytes;
	size_t body = payload_len - offset;
	if (body > limits->fragment_body_bytes) {
		body = limits->fragment_body_bytes;
	}
	const size_t need = TRANSPORT_FRAGMENT_HEADER_LEN + body;
	if (out_cap < need) {
		return 0;
	}
	out[0] = TRANSPORT_CTRL_FRAGMENT;
	memcpy(out + 1, id, TRANSPORT_MESSAGE_ID_LEN);
	out[7] = static_cast<uint8_t>(((count - 1u) << 4) | (index & 0x0fu));
	memcpy(out + 8, payload + offset, body);
	return need;
}
