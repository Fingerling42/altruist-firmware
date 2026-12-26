#include "meshcore_frame.h"

#include <stdio.h>
#include <string.h>

static int g_failed = 0;

static void expect(bool ok, const char *name)
{
	printf("%s  %s\n", ok ? "ok" : "FAIL", name);
	if (!ok) {
		g_failed = 1;
	}
}

static void expect_eq_u(unsigned got, unsigned want, const char *name)
{
	if (got == want) {
		printf("ok  %s\n", name);
		return;
	}
	printf("FAIL  %s (got %u want %u)\n", name, got, want);
	g_failed = 1;
}

/* MeshCore companion radio: MAX_FRAME_SIZE for a host command frame. */
static const unsigned kCompanionMaxFrame = 176;

int main()
{
	uint8_t out[MESHCORE_TRANSPORT_MTU];
	uint8_t id[TRANSPORT_MESSAGE_ID_LEN];

	expect_eq_u(meshcoreFragmentCount(0), 0, "count rejects empty");
	expect_eq_u(meshcoreFragmentCount(164), 1, "164 -> SINGLE");
	expect_eq_u(meshcoreFragmentCount(165), 2, "165 -> 2 fragments");
	expect_eq_u(meshcoreFragmentCount(314), 2, "314 -> 2 fragments");
	expect_eq_u(meshcoreFragmentCount(315), 3, "315 -> 3 fragments");
	expect_eq_u(meshcoreFragmentCount(MESHCORE_MAX_PAYLOAD_BYTES), 4, "628 -> 4 fragments");
	expect_eq_u(meshcoreFragmentCount(MESHCORE_MAX_PAYLOAD_BYTES + 1), 0, "629 rejected (max 4 fragments)");

	uint8_t single[164];
	memset(single, 0x5a, sizeof(single));
	expect_eq_u((unsigned)meshcoreEncodeSingle(single, sizeof(single), out, sizeof(out)), 165, "SINGLE 164 fills MTU");
	expect(out[0] == TRANSPORT_CTRL_SINGLE && out[164] == 0x5a, "SINGLE bytes");
	expect_eq_u((unsigned)meshcoreEncodeSingle(single, 165, out, sizeof(out)), 0, "SINGLE rejects 165");

	/* Spec §14: payload = 00 01 .. c7, SHA256[0:6] = 19 01 da 1c 9f 69, datagrams of 165 and 51 bytes. */
	uint8_t ex[200];
	for (size_t i = 0; i < sizeof(ex); ++i) {
		ex[i] = (uint8_t)i;
	}
	expect(transportMessageId(ex, sizeof(ex), id), "message_id spec example");
	const uint8_t ex_id[] = {0x19, 0x01, 0xda, 0x1c, 0x9f, 0x69};
	expect(memcmp(id, ex_id, sizeof(ex_id)) == 0, "message_id matches spec §14");
	size_t n = meshcoreEncodeFragment(ex, sizeof(ex), id, 0, 2, out, sizeof(out));
	expect_eq_u((unsigned)n, 165, "spec §14 fragment 0 is 165 bytes");
	expect(out[0] == TRANSPORT_CTRL_FRAGMENT && memcmp(out + 1, ex_id, 6) == 0 && out[7] == 0x10 &&
		   memcmp(out + 8, ex, 157) == 0,
	       "spec §14 fragment 0 bytes");
	n = meshcoreEncodeFragment(ex, sizeof(ex), id, 1, 2, out, sizeof(out));
	expect_eq_u((unsigned)n, 51, "spec §14 fragment 1 is 51 bytes");
	expect(out[7] == 0x11 && memcmp(out + 8, ex + 157, 43) == 0, "spec §14 fragment 1 bytes");

	uint8_t big[MESHCORE_MAX_PAYLOAD_BYTES];
	memset(big, 0xab, sizeof(big));
	expect(transportMessageId(big, sizeof(big), id), "message_id 628");
	n = meshcoreEncodeFragment(big, sizeof(big), id, 3, 4, out, sizeof(out));
	expect(n == 165 && out[7] == 0x33, "fragment 3 of 4, full body");
	expect_eq_u((unsigned)meshcoreEncodeFragment(big, sizeof(big), id, 4, 5, out, sizeof(out)), 0,
		    "FRAGMENT rejects count 5");
	expect_eq_u((unsigned)meshcoreEncodeFragment(ex, sizeof(ex), id, 0, 3, out, sizeof(out)), 0,
		    "FRAGMENT rejects count that does not match length");
	expect_eq_u((unsigned)meshcoreEncodeFragment(single, sizeof(single), id, 0, 2, out, sizeof(out)), 0,
		    "FRAGMENT rejects payload that fits SINGLE");

	uint8_t pkt[MESHCORE_CHANNEL_DATA_PACKET_MAX];
	uint8_t frame[MESHCORE_TRANSPORT_MTU];
	memset(frame, 0x41, sizeof(frame));
	n = meshcoreEncodeChannelDataPacket(2, frame, sizeof(frame), pkt, sizeof(pkt));
	expect_eq_u((unsigned)n, 3 + 5 + 165, "channel packet length for full MTU");
	const unsigned cmd_len = (unsigned)pkt[1] | ((unsigned)pkt[2] << 8);
	expect_eq_u(cmd_len, 170, "serial length field = command frame length");
	expect(cmd_len <= kCompanionMaxFrame, "command frame fits companion MAX_FRAME_SIZE");
	expect(pkt[0] == '<' && pkt[3] == 62 && pkt[4] == 2 && pkt[5] == 0xff && pkt[6] == 0x52 && pkt[7] == 0xff &&
		   memcmp(pkt + 8, frame, 165) == 0,
	       "channel packet: '<' len CMD 62, channel, flood, data_type 0xFF52 LE, frame");
	expect_eq_u((unsigned)meshcoreEncodeChannelDataPacket(2, frame, 166, pkt, sizeof(pkt)), 0,
		    "channel packet rejects frame over MTU");
	expect_eq_u((unsigned)meshcoreEncodeChannelDataPacket(2, frame, 165, pkt, 172), 0,
		    "channel packet rejects short buffer");

	if (g_failed) {
		printf("meshcore frame tests FAILED\n");
		return 1;
	}
	printf("meshcore frame tests passed\n");
	return 0;
}
