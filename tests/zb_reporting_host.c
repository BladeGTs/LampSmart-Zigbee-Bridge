// Exercise the real report wrapper with a small descriptor table and tracked buffer ownership.
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t zb_uint8_t;
typedef uint16_t zb_uint16_t;
typedef struct zb_zcl_reporting_info_s {
    uint8_t direction, ep;
    uint16_t cluster_id;
    uint8_t cluster_role;
    uint16_t attr_id;
    uint8_t flags;
    uint8_t other_fields[45];
    uint16_t manuf_code;
} zb_zcl_reporting_info_t;
typedef struct {
    uint16_t id;
    uint8_t type, access;
    uint16_t manuf_code;
} zb_zcl_attr_t;
typedef struct {
    uint16_t cluster_id;
    uint8_t role_mask;
} zb_zcl_cluster_desc_t;
typedef struct {
    uint8_t cluster_count;
    zb_zcl_cluster_desc_t *cluster_desc_list;
    uint8_t rep_info_count;
    zb_zcl_reporting_info_t *reporting_info;
} zb_af_endpoint_desc_t;
enum {
    ZB_ZCL_MANUF_CODE_INVALID = 0, ZB_ZCL_NON_MANUFACTURER_SPECIFIC = 0xffff,
    ZB_ZCL_ATTR_MANUF_SPEC = 0x20, ZB_ZCL_ATTR_ACCESS_REPORTING = 4,
    ZB_ZCL_REPORTING_SLOT_BUSY = 1, ZB_ZCL_REPORT_ATTR = 2,
    ZB_ZCL_REPORT_IS_ALLOWED = 4, ZB_ZCL_REPORTING_STOP = 8,
    ZB_ZCL_REPORT_IS_FIRST = 64, ZB_ZCL_CLUSTER_SERVER_ROLE = 1,
    RET_OK = 0, RET_ERROR = -1,
};
#define ESP_LOGW(tag, ...) ((void)(tag))

static zb_zcl_reporting_info_t slots[8];
static zb_zcl_cluster_desc_t clusters[2];
static zb_af_endpoint_desc_t endpoint;
static zb_zcl_attr_t attr;
static bool exists, reject, batch;
static unsigned sends, frees, lookups, scheduled;
static const uint8_t buffer_id = 29;
static const uint16_t standard = ZB_ZCL_NON_MANUFACTURER_SPECIFIC;

static zb_af_endpoint_desc_t *zb_af_get_endpoint_desc(uint8_t ep)
{
    return ep == 2 ? &endpoint : NULL;
}
static zb_zcl_attr_t *zb_zcl_get_attr_desc_manuf_a(uint8_t ep, uint16_t cluster, uint8_t role,
                                                  uint16_t id, uint16_t manufacturer)
{
    assert(ep == 2 && cluster == 0x0300 && role == ZB_ZCL_CLUSTER_SERVER_ROLE);
    ++lookups;
    return exists && attr.id == id && attr.manuf_code == manufacturer ? &attr : NULL;
}
static void zb_zcl_reporting_cb(uint8_t buf)
{
    (void)buf;
}
static int zb_schedule_app_callback(void (*cb)(uint8_t), uint8_t buf)
{
    assert(cb == zb_zcl_reporting_cb && buf == buffer_id);
    assert(!scheduled && !sends && !frees);
    ++scheduled;
    return reject ? RET_ERROR : RET_OK;
}
static void zb_buf_free(uint8_t buf)
{
    assert(buf == buffer_id && !frees && !sends && scheduled == 1 && reject);
    ++frees;
}
static uint8_t stopped(uint8_t flags)
{
    return (flags | ZB_ZCL_REPORTING_STOP) & ~(ZB_ZCL_REPORT_ATTR | ZB_ZCL_REPORT_IS_ALLOWED);
}
void __real_zb_zcl_send_report_attr_command(zb_zcl_reporting_info_t *r, uint8_t buf)
{
    assert(r == &slots[0] && exists && r->manuf_code == attr.manuf_code);
    assert(buf == buffer_id && !frees && !sends && !scheduled);
    if (batch) {
        assert(slots[1].manuf_code == standard);
        assert(slots[2].flags == stopped(r->flags));
    }
    ++sends;
}
#include "zb_reporting.c"

static void setup(void)
{
    sends = frees = lookups = scheduled = 0;
    reject = batch = false;
    exists = true;
    memset(slots, 0, sizeof(slots));
    slots[0] = (zb_zcl_reporting_info_t){
        .ep = 2, .cluster_id = 0x0300, .cluster_role = ZB_ZCL_CLUSTER_SERVER_ROLE,
        .attr_id = 7, .manuf_code = standard,
        .flags = ZB_ZCL_REPORTING_SLOT_BUSY | ZB_ZCL_REPORT_ATTR |
                 ZB_ZCL_REPORT_IS_ALLOWED | ZB_ZCL_REPORT_IS_FIRST,
        .other_fields = {42, 17},
    };
    attr = (zb_zcl_attr_t){.id = slots[0].attr_id, .manuf_code = standard,
                           .access = ZB_ZCL_ATTR_ACCESS_REPORTING};
    clusters[0] = (zb_zcl_cluster_desc_t){8, ZB_ZCL_CLUSTER_SERVER_ROLE};
    clusters[1] = (zb_zcl_cluster_desc_t){0x0300, ZB_ZCL_CLUSTER_SERVER_ROLE};
    endpoint = (zb_af_endpoint_desc_t){2, clusters, sizeof(slots) / sizeof(*slots), slots};
}

static void dispatch(uint8_t buf, bool valid)
{
    zb_zcl_reporting_info_t expected;
    memcpy(&expected, &slots[0], sizeof(expected));
    if (valid) expected.manuf_code = attr.manuf_code;
    else expected.flags = stopped(expected.flags);
    __wrap_zb_zcl_send_report_attr_command(&slots[0], buf);
    assert(sends == (unsigned)(valid && buf));
    assert(scheduled == (unsigned)(!valid && buf));
    assert(frees == (unsigned)(scheduled && reject));
    assert(!memcmp(&expected, &slots[0], sizeof(expected)));
}

static void check_batch(void)
{
    batch = true;
    for (unsigned i = 1; i < endpoint.rep_info_count; ++i) {
        slots[i] = slots[0];
        slots[i].manuf_code = ZB_ZCL_MANUF_CODE_INVALID;
    }
    slots[2].attr_id = 17;
    slots[3].ep = 1;
    slots[4].cluster_id = 8;
    slots[5].direction = 1;
    slots[6].flags &= ~ZB_ZCL_REPORTING_SLOT_BUSY;
    slots[7].flags |= ZB_ZCL_REPORTING_STOP;
    zb_zcl_reporting_info_t expected[8];
    memcpy(expected, slots, sizeof(slots));
    expected[1].manuf_code = standard;
    expected[2].flags = stopped(expected[2].flags);
    dispatch(buffer_id, true);
    assert(!memcmp(expected, slots, sizeof(slots)));
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    setup();
    if (!strcmp(argv[1], "valid")) {
        dispatch(buffer_id, true);
        setup();
        slots[0].manuf_code = attr.manuf_code = 0x1234;
        attr.access |= ZB_ZCL_ATTR_MANUF_SPEC;
        dispatch(buffer_id, true);
    } else if (!strcmp(argv[1], "repair")) {
        slots[0].manuf_code = ZB_ZCL_MANUF_CODE_INVALID;
        dispatch(buffer_id, true);
        setup();
        slots[0].manuf_code = ZB_ZCL_MANUF_CODE_INVALID;
        attr.access |= ZB_ZCL_ATTR_MANUF_SPEC;
        dispatch(buffer_id, false);
    } else if (!strcmp(argv[1], "missing")) {
        exists = false;
        dispatch(buffer_id, false);
        setup();
        exists = false;
        slots[0].manuf_code = ZB_ZCL_MANUF_CODE_INVALID;
        dispatch(buffer_id, false);
    } else if (!strcmp(argv[1], "schedule")) {
        reject = true;
        exists = false;
        dispatch(buffer_id, false);
    } else if (!strcmp(argv[1], "descriptor")) {
        slots[0].ep = 3;
        dispatch(buffer_id, false);
        assert(!lookups);
        setup();
        endpoint.cluster_desc_list = NULL;
        dispatch(buffer_id, false);
        assert(!lookups);
        setup();
        endpoint.cluster_count = 1;
        dispatch(buffer_id, false);
        assert(!lookups);
        setup();
        clusters[1].role_mask = 2;
        dispatch(buffer_id, false);
        assert(!lookups);
    } else if (!strcmp(argv[1], "batch")) {
        check_batch();
    } else if (!strcmp(argv[1], "vendor")) {
        slots[0].manuf_code = 0x5678;
        dispatch(buffer_id, false);
    } else if (!strcmp(argv[1], "empty")) {
        slots[0].manuf_code = ZB_ZCL_MANUF_CODE_INVALID;
        dispatch(0, true);
        setup();
        exists = false;
        dispatch(0, false);
        setup();
        __wrap_zb_zcl_send_report_attr_command(NULL, 0);
        assert(!frees && !sends && !lookups && !scheduled);
        __wrap_zb_zcl_send_report_attr_command(NULL, buffer_id);
        assert(!frees && !sends && !lookups && scheduled == 1);
    } else assert(false);
}
