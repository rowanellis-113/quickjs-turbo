/* Shared inspector host:port and environment-variable parser used by
 * cdp-server.c and qjs-cli-inspect.inc. MIT, as quickjs.c. */
#ifndef QJS_DEBUG_INSPECT_SPEC_H
#define QJS_DEBUG_INSPECT_SPEC_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline int qjs_inspect_ascii_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z')
            ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
            cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb)
            return 0;
    }
    return *a == '\0' && *b == '\0';
}

static inline int qjs_inspect_env_is_active(const char *val)
{
    return val && val[0] && strcmp(val, "0") != 0 && !qjs_inspect_ascii_ieq(val, "false");
}

/* Parse host:port, [::1]:port, :port, port, or hostname.
 * When allow_bool_default != 0 (env-var mode), "1"/"true" returns 1 with
 * default 127.0.0.1:9229 and "0"/"false" returns 0.
 * Returns: 1 = active & parsed, 0 = empty/disabled (defaults written), -1 = invalid. */
static inline int qjs_inspect_parse_host_port(const char *spec, char *host_buf, size_t host_cap,
                                              uint16_t *out_port, int allow_bool_default)
{
    const char *colon;
    unsigned long pval;
    char *endp = NULL;

    snprintf(host_buf, host_cap, "127.0.0.1");
    *out_port = 9229;

    if (!spec || !spec[0])
        return 0;
    if (allow_bool_default) {
        if (strcmp(spec, "1") == 0 || qjs_inspect_ascii_ieq(spec, "true"))
            return 1;
        if (strcmp(spec, "0") == 0 || qjs_inspect_ascii_ieq(spec, "false"))
            return 0;
    }

    if (spec[0] == '[') {
        const char *rb = strchr(spec, ']');
        size_t hlen;
        if (!rb)
            return -1;
        hlen = (size_t)(rb - spec - 1);
        if (hlen == 0 || hlen >= host_cap)
            return -1;
        memcpy(host_buf, spec + 1, hlen);
        host_buf[hlen] = '\0';
        if (rb[1] == '\0')
            return 1;
        if (rb[1] != ':' || rb[2] == '\0' || rb[2] < '0' || rb[2] > '9')
            return -1;
        pval = strtoul(rb + 2, &endp, 10);
        if (!endp || *endp != '\0' || pval > 65535ul)
            return -1;
        *out_port = (uint16_t)pval;
        return 1;
    }

    colon = strrchr(spec, ':');
    if (colon) {
        size_t hlen = (size_t)(colon - spec);
        if (strchr(spec, ':') != colon)
            return -1;
        if (colon[1] == '\0' || colon[1] < '0' || colon[1] > '9')
            return -1;
        if (hlen > 0) {
            if (hlen >= host_cap)
                return -1;
            memcpy(host_buf, spec, hlen);
            host_buf[hlen] = '\0';
        }
        pval = strtoul(colon + 1, &endp, 10);
        if (!endp || *endp != '\0' || pval > 65535ul)
            return -1;
        *out_port = (uint16_t)pval;
        return 1;
    }

    /* Digits only -> port; otherwise hostname/IP with default port 9229. */
    if (spec[0] >= '0' && spec[0] <= '9') {
        pval = strtoul(spec, &endp, 10);
        if (endp && *endp == '\0') {
            if (pval > 65535ul)
                return -1;
            *out_port = (uint16_t)pval;
            return 1;
        }
    }
    if (strlen(spec) >= host_cap)
        return -1;
    snprintf(host_buf, host_cap, "%s", spec);
    return 1;
}

#endif /* QJS_DEBUG_INSPECT_SPEC_H */
