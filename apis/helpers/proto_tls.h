#ifndef ALTRUIST_PROTO_TLS_H
#define ALTRUIST_PROTO_TLS_H

#include <stddef.h>

/*
 * Public root currently anchoring ingest.sensors.social (GTS Root R4).
 * Leaf SAN is sensors.social / *.sensors.social. Do not substitute ISRG/LE.
 * Source: https://pki.goog/repo/certs/gtsr4.pem (valid 2016-06-22 .. 2036-06-22).
 */
static const char PROTO_INGEST_ROOT_CA[] =
	"-----BEGIN CERTIFICATE-----\n"
	"MIICCTCCAY6gAwIBAgINAgPlwGjvYxqccpBQUjAKBggqhkjOPQQDAzBHMQswCQYD\n"
	"VQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEUMBIG\n"
	"A1UEAxMLR1RTIFJvb3QgUjQwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAwMDAw\n"
	"WjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2Vz\n"
	"IExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjQwdjAQBgcqhkjOPQIBBgUrgQQAIgNi\n"
	"AATzdHOnaItgrkO4NcWBMHtLSZ37wWHO5t5GvWvVYRg1rkDdc/eJkTBa6zzuhXyi\n"
	"QHY7qca4R9gq55KRanPpsXI5nymfopjTX15YhmUPoYRlBtHci8nHc8iMai/lxKvR\n"
	"HYqjQjBAMA4GA1UdDwEB/wQEAwIBhjAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW\n"
	"BBSATNbrdP9JNqPV2Py1PsVq8JQdjDAKBggqhkjOPQQDAwNpADBmAjEA6ED/g94D\n"
	"9J+uHXqnLrmvT/aDHQ4thQEd0dlq7A/Cr8deVl5c1RxYIigL9zC2L7F8AjEA8GE8\n"
	"p/SgguMh1YQdc4acLa/KNJvxn7kjNuK8YAOdgLOaVsjh4rsUecrNIdSUtUlD\n"
	"-----END CERTIFICATE-----\n";

/** True for sensors.social and one label under it (ingest.sensors.social). */
inline bool protoHttpsShouldVerify(const char *host)
{
	if (!host || !host[0]) {
		return false;
	}
	static const char kSuffix[] = "sensors.social";
	const size_t m = sizeof(kSuffix) - 1;
	size_t n = 0;
	while (host[n] != '\0') {
		++n;
	}
	if (n < m) {
		return false;
	}
	if (n > m && host[n - m - 1] != '.') {
		return false;
	}
	const char *tail = host + (n - m);
	for (size_t i = 0; i < m; ++i) {
		char a = tail[i];
		if (a >= 'A' && a <= 'Z') {
			a = static_cast<char>(a + 32);
		}
		if (a != kSuffix[i]) {
			return false;
		}
	}
	return true;
}

#endif
