// ESP Zigbee 1.6.9 may restore a report whose attribute no longer resolves.
// The report sender assumes that lookup always succeeds. Validate the in-RAM
// records on the Zigbee task without resetting the network or report table.
// https://github.com/espressif/esp-zigbee-sdk/issues/86
#include <stdbool.h>
#include "zboss_api.h"
#include "esp_log.h"

void __real_zb_zcl_send_report_attr_command(zb_zcl_reporting_info_t *rep, zb_uint8_t param);

static bool has_cluster(const zb_af_endpoint_desc_t *ep, const zb_zcl_reporting_info_t *rep)
{
    if (!ep || !ep->cluster_desc_list) return false;
    for (unsigned i = 0; i < ep->cluster_count; ++i) {
        const zb_zcl_cluster_desc_t *cluster = &ep->cluster_desc_list[i];
        if (cluster->cluster_id == rep->cluster_id && (cluster->role_mask & rep->cluster_role))
            return true;
    }
    return false;
}

static zb_zcl_attr_t *lookup(const zb_zcl_reporting_info_t *rep, zb_uint16_t manufacturer)
{
    return zb_zcl_get_attr_desc_manuf_a(rep->ep, rep->cluster_id, rep->cluster_role,
                                        rep->attr_id, manufacturer);
}

static bool check_report(const zb_af_endpoint_desc_t *ep, zb_zcl_reporting_info_t *rep)
{
    if (has_cluster(ep, rep)) {
        if (lookup(rep, rep->manuf_code)) return true;
        // A restored zero is an invalid manufacturer code. Only substitute
        // the standard marker for an existing non-vendor attribute.
        if (rep->manuf_code == ZB_ZCL_MANUF_CODE_INVALID) {
            zb_zcl_attr_t *standard = lookup(rep, ZB_ZCL_NON_MANUFACTURER_SPECIFIC);
            if (standard && !(standard->access & ZB_ZCL_ATTR_MANUF_SPEC)) {
                rep->manuf_code = ZB_ZCL_NON_MANUFACTURER_SPECIFIC;
                ESP_LOGW("LAMP_ZB", "ZB repaired report ep=%u cluster=%04x attr=%04x",
                         rep->ep, rep->cluster_id, rep->attr_id);
                return true;
            }
        }
    }
    rep->flags |= ZB_ZCL_REPORTING_STOP;
    rep->flags &= ~(ZB_ZCL_REPORT_ATTR | ZB_ZCL_REPORT_IS_ALLOWED);
    ESP_LOGW("LAMP_ZB", "ZB skipped invalid report ep=%u cluster=%04x attr=%04x manuf=%04x",
             rep->ep, rep->cluster_id, rep->attr_id, rep->manuf_code);
    return false;
}

void __wrap_zb_zcl_send_report_attr_command(zb_zcl_reporting_info_t *rep, zb_uint8_t param)
{
    if (rep) {
        zb_af_endpoint_desc_t *ep = zb_af_get_endpoint_desc(rep->ep);
        if (check_report(ep, rep) && param) {
            // ZBOSS can include other attributes of this cluster in one frame.
            for (unsigned i = 0; ep->reporting_info && i < ep->rep_info_count; ++i) {
                zb_zcl_reporting_info_t *other = &ep->reporting_info[i];
                if (other != rep && other->direction == 0 && other->ep == rep->ep &&
                    other->cluster_id == rep->cluster_id && (other->flags & ZB_ZCL_REPORTING_SLOT_BUSY)
                    && !(other->flags & ZB_ZCL_REPORTING_STOP)) check_report(ep, other);
            }
            __real_zb_zcl_send_report_attr_command(rep, param);
            return;
        }
    }
    // Complete a skipped transmission on the next scheduler iteration.
    // The stack reuses this buffer for the next attribute report.
    if (param && zb_schedule_app_callback(zb_zcl_reporting_cb, param) != RET_OK) zb_buf_free(param);
}
