#include "meshtastic_frame.h"

#include "transport_frame.h"

static const TransportFrameLimits kMeshtasticLimits = {MESHTASTIC_SINGLE_MAX_BYTES, MESHTASTIC_FRAGMENT_BODY_BYTES,
							MESHTASTIC_MAX_FRAGMENTS};

uint8_t meshtasticFragmentCount(size_t payload_len)
{
	return transportFragmentCount(&kMeshtasticLimits, payload_len);
}

bool meshtasticMessageId(const uint8_t *payload, size_t payload_len, uint8_t id_out[MESHTASTIC_MESSAGE_ID_LEN])
{
	return transportMessageId(payload, payload_len, id_out);
}

size_t meshtasticEncodeSingle(const uint8_t *payload, size_t payload_len, uint8_t *out, size_t out_cap)
{
	return transportEncodeSingle(&kMeshtasticLimits, payload, payload_len, out, out_cap);
}

size_t meshtasticEncodeFragment(const uint8_t *payload, size_t payload_len, const uint8_t id[MESHTASTIC_MESSAGE_ID_LEN],
				uint8_t index, uint8_t count, uint8_t *out, size_t out_cap)
{
	return transportEncodeFragment(&kMeshtasticLimits, payload, payload_len, id, index, count, out, out_cap);
}
