#include "proto_tls.h"

#include <stdio.h>

static int g_failed = 0;

static void expect(bool ok, const char *name)
{
	if (ok) {
		printf("ok  %s\n", name);
		return;
	}
	printf("FAIL  %s\n", name);
	g_failed = 1;
}

int main(void)
{
	expect(protoHttpsShouldVerify("ingest.sensors.social"), "ingest");
	expect(protoHttpsShouldVerify("INGEST.SENSORS.SOCIAL"), "ingest case");
	expect(protoHttpsShouldVerify("sensors.social"), "apex");
	expect(protoHttpsShouldVerify("foo.sensors.social"), "one label");
	expect(!protoHttpsShouldVerify("sensors.social.evil.com"), "suffix spoof");
	expect(!protoHttpsShouldVerify("notsensors.social"), "suffix glue");
	expect(!protoHttpsShouldVerify("example.com"), "other host");
	expect(!protoHttpsShouldVerify(""), "empty");
	expect(!protoHttpsShouldVerify(nullptr), "null");
	return g_failed ? 1 : 0;
}
