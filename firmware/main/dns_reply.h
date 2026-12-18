// The captive portal's DNS answer (Phase 4.1; captive.c serves it on UDP 53 while Wi-Fi mode is on). Pure C, no
// lwIP: host-tested (test/host/test_phase4_1.c). Every query is untrusted. The parser reads only the 12-byte header
// and the one question, each byte bounds-checked against the packet length; it never follows a compression pointer
// (a query's first name has nothing before it to point at, so a pointer there is malformed and dropped).
//
// Answer: the question copied back, and for QTYPE A (or ANY) in class IN one A record, ip (network byte order
// bytes a.b.c.d), TTL DNS_REPLY_TTL_S, the name as a pointer to the question (0xC00C). Any other type in class IN
// gets NOERROR with no answer (NODATA), so a client asking AAAA or HTTPS falls back to A. Dropped (0 returned, no
// reply): shorter than the header, longer than DNS_QUERY_MAX, a response (QR set), an opcode other than QUERY, not
// exactly one question, any answer or authority record, a malformed or truncated name, a class other than IN, or
// an answer that would not fit in cap. Additional records (an EDNS OPT) are ignored and not echoed.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DNS_QUERY_MAX    512   // the classic UDP DNS limit; larger datagrams are dropped
#define DNS_REPLY_MAX    (12 + 255 + 4 + 16)   // header, the longest name and QTYPE/QCLASS, one A record
#define DNS_REPLY_TTL_S  10    // short: the phone may cache it, and these names are not ours

// Builds the reply to the query q[0..qlen) into out[0..cap). Returns the reply's length, or 0 to drop the query.
size_t dns_reply_build(const uint8_t *q, size_t qlen, uint8_t *out, size_t cap, const uint8_t ip[4]);

// Phase 4.3: as dns_reply_build, but the question's name (dotted, no trailing dot, len bytes; at most 254) goes to
// policy first: a name it rejects, or one with a '.' or a NUL inside a label, is answered REFUSED (QR 1, the RD bit
// as asked, RCODE 5, the question echoed, no records) and *refused (if not NULL) is set. policy NULL = answer every
// name (= dns_reply_build). Malformed queries are dropped exactly as there.
#define DNS_RCODE_REFUSED 5
typedef bool (*dns_name_policy_fn)(const char *name, size_t len);
size_t dns_reply_build_policy(const uint8_t *q, size_t qlen, uint8_t *out, size_t cap, const uint8_t ip[4],
                              dns_name_policy_fn policy, bool *refused);
