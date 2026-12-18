// The captive portal's DNS answer (dns_reply.h).
#include "dns_reply.h"

#include <string.h>

#define DNS_HDR      12
#define DNS_NAME_MAX 255   // RFC 1035 3.1: the whole encoded name, length bytes and the final 0 included
#define TYPE_A       1
#define TYPE_ANY     255
#define CLASS_IN     1

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

size_t dns_reply_build(const uint8_t *q, size_t qlen, uint8_t *out, size_t cap, const uint8_t ip[4])
{
    return dns_reply_build_policy(q, qlen, out, cap, ip, NULL, NULL);
}

size_t dns_reply_build_policy(const uint8_t *q, size_t qlen, uint8_t *out, size_t cap, const uint8_t ip[4],
                              dns_name_policy_fn policy, bool *refused)
{
    if (refused != NULL) {
        *refused = false;
    }
    if (q == NULL || out == NULL || ip == NULL || qlen < DNS_HDR || qlen > DNS_QUERY_MAX) {
        return 0;
    }
    uint16_t flags = rd16(q + 2);
    if ((flags & 0x8000) || ((flags >> 11) & 0xF) != 0) {   // a response, or not a standard query
        return 0;
    }
    if (rd16(q + 4) != 1 || rd16(q + 6) != 0 || rd16(q + 8) != 0) {   // QDCOUNT 1, ANCOUNT 0, NSCOUNT 0
        return 0;
    }
    // The question's name: labels of 1..63 bytes, then a 0 byte. Every read is checked against qlen first.
    size_t i = DNS_HDR;
    // Phase 4.3: the name in dotted form, for the policy. Static, off the caller's stack (captive.c calls this from
    // lwIP's TCP/IP task, 3 KB of stack); so this function is not reentrant (it has one caller task).
    static char name[DNS_NAME_MAX];
    size_t nlen = 0;
    bool name_ok = true;              // false: a label holds a '.' or a NUL (never one of the policy's names)
    for (;;) {
        if (i >= qlen) {
            return 0;                 // truncated inside the name
        }
        uint8_t l = q[i];
        if (l == 0) {
            i++;
            break;
        }
        if (l & 0xC0) {
            return 0;                 // a compression pointer (11) or a reserved label type (01, 10)
        }
        if (i + 1 + l > qlen) {
            return 0;                 // the label runs past the packet
        }
        if (nlen + (nlen ? 1u : 0u) + l < sizeof(name)) {
            if (nlen) {
                name[nlen++] = '.';
            }
            for (size_t k = 0; k < l; k++) {
                char c = (char)q[i + 1 + k];
                name_ok = name_ok && c != '.' && c != '\0';
                name[nlen++] = c;
            }
        }
        i += 1u + l;
        if (i - DNS_HDR + 1 > DNS_NAME_MAX) {
            return 0;                 // longer than 255 bytes with the final 0
        }
    }
    if (i + 4 > qlen) {
        return 0;                     // no room for QTYPE and QCLASS
    }
    uint16_t qtype = rd16(q + i), qclass = rd16(q + i + 2);
    if (qclass != CLASS_IN) {
        return 0;
    }
    size_t qend = i + 4;              // header + question; anything after it (EDNS) is not echoed
    if (policy != NULL && !(name_ok && policy(name, nlen))) {
        // Phase 4.3: not one of the names the puck answers: REFUSED (RCODE 5), the question echoed, no records
        if (qend > cap) {
            return 0;
        }
        memcpy(out, q, qend);
        wr16(out + 2, (uint16_t)(0x8000 | (flags & 0x0100) | DNS_RCODE_REFUSED));
        wr16(out + 6, 0);
        wr16(out + 8, 0);
        wr16(out + 10, 0);
        if (refused != NULL) {
            *refused = true;
        }
        return qend;
    }
    int answer = qtype == TYPE_A || qtype == TYPE_ANY;
    size_t len = qend + (answer ? 16u : 0u);
    if (len > cap) {
        return 0;
    }
    memcpy(out, q, qend);
    // QR 1, opcode 0, AA 1, TC 0, RD as asked, RA 0, Z 0, RCODE 0 (NOERROR)
    wr16(out + 2, (uint16_t)(0x8000 | 0x0400 | (flags & 0x0100)));
    wr16(out + 6, answer ? 1 : 0);    // ANCOUNT
    wr16(out + 8, 0);                 // NSCOUNT
    wr16(out + 10, 0);                // ARCOUNT
    if (answer) {
        uint8_t *a = out + qend;
        wr16(a, 0xC00C);              // the name: a pointer to the question's name at offset 12
        wr16(a + 2, TYPE_A);
        wr16(a + 4, CLASS_IN);
        wr16(a + 6, 0);
        wr16(a + 8, DNS_REPLY_TTL_S);
        wr16(a + 10, 4);
        memcpy(a + 12, ip, 4);
    }
    return len;
}
