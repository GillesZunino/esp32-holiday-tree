// -----------------------------------------------------------------------------------
// Copyright 2024, Gilles Zunino
// -----------------------------------------------------------------------------------

#include <string.h>

#include <esp_check.h>
#include <esp_log.h>
#include <esp_avrc_api.h>

#include "bt/utilities/bt_bd_addr_utilities.h"
#include "bt/utilities/bt_avrc_utilities.h"

#include "bt/bt_work_dispatcher.h"
#include "bt/bt_avrc_volume.h"
#include "bt/bt_avrc_controller.h"



// Bluetooth AVRC Controller log tags
static const char* BtAvrcControllerTag = "bt_avrc_ct";


// Commands Transaction Labels = These must be the same across notifications - There is a maximum of 15 transaction labels
static const uint8_t CommandGetCapabilitiesTransactionLabel = 0;
static const uint8_t CommandGetMetadataTransactionLabel = 1;

// Notification Transaction Labels = These must be the same across notifications - There is a maximum of 15 transaction labels
static const uint8_t NotificationTrackChangeTransactionLabel = 2;
static const uint8_t NotificationPlaybackChangeTransactionLabel = 3;
static const uint8_t NotificationPlayPositionChangedTransactionLabel = 4;

static const uint32_t NotificationTrackChangeIntervalInSeconds = 1;


// Stores notification capabilities of the Controller sending us audio via A2DP
static esp_avrc_rn_evt_cap_mask_t s_avrc_peer_notifications_capabilities = {0};

// The current A2DP connection handle
static esp_a2d_conn_hdl_t s_avrc_controller_a2dp_connection_handle = ESP_A2D_INVALID_CONN_HDL;


static void avrc_controller_event_handler(uint16_t event, void* rawParam);
static esp_err_t handle_controller_notification_event(uint8_t event, esp_avrc_rn_param_t *params);
static esp_err_t register_for_notification(esp_avrc_rn_event_ids_t event_to_register_for, uint8_t transactionLabel);
static esp_err_t register_for_notification_with_parameter(esp_avrc_rn_event_ids_t event_to_register_for, uint8_t transactionLabel, uint32_t eventParameter);


void avrc_controller_callback(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t* param) {
    switch (event) {
        case ESP_AVRC_CT_METADATA_RSP_EVT: {
            int attr_length = param->meta_rsp.attr_length;
            if (attr_length < 0) {
                ESP_LOGE(BtAvrcControllerTag, "%s() [CT] ESP_AVRC_CT_METADATA_RSP_EVT could not be handled. Invalid attr_length: %" PRId32, __func__, (int32_t) attr_length);
            } else {
                if ((attr_length > 0) && (param->meta_rsp.attr_text == NULL)) {
                    ESP_LOGE(BtAvrcControllerTag, "%s() [CT] ESP_AVRC_CT_METADATA_RSP_EVT could not be handled. NULL attr_text with length: %" PRId32, __func__, (int32_t) attr_length);
                } else {
                    // Copy metadata strings before enqueuing the event
                    uint8_t* attrText = (uint8_t *) malloc((size_t) attr_length + 1U);
                    if (attrText != NULL) {
                        if (attr_length > 0) {
                            memcpy(attrText, param->meta_rsp.attr_text, (size_t) attr_length);
                        }
                        attrText[attr_length] = 0;

                        // Save the current metadata string
                        uint8_t* original_attrText = param->meta_rsp.attr_text;
                        param->meta_rsp.attr_text = attrText;

                        // Queue event for processing - Free allocated metadata on failure - The callback calls free() on allocated memory
                        bool eventQueued = queue_bluetooth_workitem(avrc_controller_event_handler, event, param, sizeof(esp_avrc_ct_cb_param_t));
                        if (!eventQueued) {
                            free(param->meta_rsp.attr_text);
                        }

                        // Restore metadata string
                        param->meta_rsp.attr_text = original_attrText;
                    } else {
                        ESP_LOGE(BtAvrcControllerTag, "%s() [CT] ESP_AVRC_CT_METADATA_RSP_EVT could not be handled. Failed to allocate: %" PRId32, __func__, (int32_t) param->meta_rsp.attr_length);
                    }
                }
            }
        }
        break;

        default: {
            bool eventQueued = queue_bluetooth_workitem(avrc_controller_event_handler, event, param, sizeof(esp_avrc_ct_cb_param_t));
            if (!eventQueued) {
                ESP_LOGE(BtAvrcControllerTag, "%s() [CT] could not queue event %" PRId32 " to Bluetooth dispatcher", __func__, (int32_t) event);
            }
        }
        break;
    }
}

static void avrc_controller_event_handler(uint16_t event, void* rawParam) {
    esp_avrc_ct_cb_param_t* params = (esp_avrc_ct_cb_param_t *) rawParam;
    switch (event) {
        case ESP_AVRC_CT_CONNECTION_STATE_EVT: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            char bdaStr[18];
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_CONNECTION_STATE_EVT %s remote [%s]",
                    params->conn_stat.connected ? "connected to" : "disconnected from", get_bda_string(params->conn_stat.remote_bda, bdaStr));
#endif
            // Capture / Reset A2DP connection handle
            s_avrc_controller_a2dp_connection_handle = params->conn_stat.connected ? params->conn_stat.conn_hdl : ESP_A2D_INVALID_CONN_HDL;

            // When connected, retrieve remote AVRC TG supported notification events so we can subscribe to notifications (play, pause ...)
            s_avrc_peer_notifications_capabilities.bits = 0;
            if (params->conn_stat.connected) {
                if (esp_avrc_ct_send_get_rn_capabilities_cmd_by_handle(s_avrc_controller_a2dp_connection_handle, CommandGetCapabilitiesTransactionLabel) != ESP_OK) {
                    ESP_LOGE(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_CONNECTION_STATE_EVT failed in esp_avrc_ct_send_get_rn_capabilities_cmd()");
                }
            }
        }
        break;

        case ESP_AVRC_CT_METADATA_RSP_EVT: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG            
            uint8_t attributeId = params->meta_rsp.attr_id;
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_METADATA_RSP_EVT -> %s (0x%" PRIx8 "): '%s'", get_avrc_metadata_attribute_name(attributeId), attributeId , params->meta_rsp.attr_text);
#endif
            if (params->meta_rsp.attr_text != NULL) {
                // Free memory we allocated for the metadata string
                free(params->meta_rsp.attr_text);
                params->meta_rsp.attr_text = NULL;
            }
        }
        break;

        case ESP_AVRC_CT_PLAY_STATUS_RSP_EVT: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_PLAY_STATUS_RSP_EVT");
#endif
        }
        break;

       case ESP_AVRC_CT_CHANGE_NOTIFY_EVT: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG

            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_CHANGE_NOTIFY_EVT -> %s (0x%" PRIx8 ")", get_avrc_notification_name(params->change_ntf.event_id), params->change_ntf.event_id);
#endif
            if (handle_controller_notification_event(params->change_ntf.event_id, &params->change_ntf.event_parameter) != ESP_OK) {
                ESP_LOGE(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_CHANGE_NOTIFY_EVT failed in handle_controller_notification_event()");
            }
        }
        break;

        case ESP_AVRC_CT_REMOTE_FEATURES_EVT: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_REMOTE_FEATURES_EVT feature mask: 0x%"PRIx32", TG features: 0x%"PRIx16, params->rmt_feats.feat_mask, params->rmt_feats.tg_feat_flag);
            
            // Features
            char* featuresStr[6];
            get_avrc_feature_names(params->rmt_feats.feat_mask, featuresStr);
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_REMOTE_FEATURES_EVT rmt_feats.feat_mask (0x%"PRIx32")", params->rmt_feats.feat_mask);
            for (uint8_t index = 0; (index < 6) && (featuresStr[index] != NULL); index++) {
                ESP_LOGI(BtAvrcControllerTag, "[CT]\t%s", featuresStr[index]);
            }

            // TG feature flags
            char* featureFlagsStr[6];
            get_avrc_target_feature_flags(params->rmt_feats.tg_feat_flag, featureFlagsStr);
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_REMOTE_FEATURES_EVT rmt_feats.tg_feat_flag (0x%"PRIx16")", params->rmt_feats.tg_feat_flag);
            for (uint8_t index = 0; (index < 6) && (featureFlagsStr[index] != NULL); index++) {
                ESP_LOGI(BtAvrcControllerTag, "[TG]\t%s", featureFlagsStr[index]);
            }
#endif
        }
        break;

        case ESP_AVRC_CT_GET_RN_CAPABILITIES_RSP_EVT: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_GET_RN_CAPABILITIES_RSP_EVT remote rn_cap: count %" PRIu8 ", bitmask 0x%" PRIx16, params->get_rn_caps_rsp.cap_count, params->get_rn_caps_rsp.evt_set.bits);
#endif
            // Capture remote controller capabilities - We will need them when a notification is received and we need to re-attach the event notification
            s_avrc_peer_notifications_capabilities.bits = params->get_rn_caps_rsp.evt_set.bits;
            
            // We now have the remote controller capabilities. Register for notifications we need and are supported
            register_for_notification(ESP_AVRC_RN_TRACK_CHANGE, NotificationTrackChangeTransactionLabel);
            register_for_notification(ESP_AVRC_RN_PLAY_STATUS_CHANGE, NotificationPlaybackChangeTransactionLabel);
            register_for_notification_with_parameter(ESP_AVRC_RN_PLAY_POS_CHANGED, NotificationPlayPositionChangedTransactionLabel, NotificationTrackChangeIntervalInSeconds);
        }
        break;

        case ESP_AVRC_CT_SET_ABSOLUTE_VOLUME_RSP_EVT: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            uint8_t volumeAvrc = params->set_volume_rsp.volume;
            uint16_t volumePercent = AVRC_VOLUME_TO_PERCENT(volumeAvrc);
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_SET_ABSOLUTE_VOLUME_RSP_EVT volume: %" PRIu8 " (%" PRIu16 "%%)", volumeAvrc, volumePercent);
#endif
        }
        break;

        case ESP_AVRC_CT_PROF_STATE_EVT: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] ESP_AVRC_CT_PROF_STATE_EVT avrc_ct_init_stat.state '%s'", get_avrc_init_state_name(params->avrc_ct_init_stat.state));
#endif     
        }
        break;

        default:
            ESP_LOGW(BtAvrcControllerTag, "%s() [CT] received unknown event: %" PRId16, __func__, (int16_t) event);
            break;
    }
}

static esp_err_t handle_controller_notification_event(uint8_t event, esp_avrc_rn_param_t *params) {
    switch (event) {
        case ESP_AVRC_RN_VOLUME_CHANGE: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] [NOTIFY] ESP_AVRC_RN_VOLUME_CHANGE - Volume changed: %" PRIu8 " (0x%" PRIx8 ")", params->volume, params->volume);
#endif
            return ESP_OK;
        }

        case ESP_AVRC_RN_PLAY_STATUS_CHANGE: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] [NOTIFY] ESP_AVRC_RN_PLAY_STATUS_CHANGE - Playback status changed - %s (0x%" PRIx32 ")", get_avrc_playback_stat_name(params->playback), (uint32_t) params->playback);
#endif
            return register_for_notification(ESP_AVRC_RN_PLAY_STATUS_CHANGE, NotificationPlaybackChangeTransactionLabel);
        }

        case ESP_AVRC_RN_TRACK_CHANGE: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] [NOTIFY] ESP_AVRC_RN_TRACK_CHANGE");
#endif
            esp_err_t send_err = esp_avrc_ct_send_metadata_cmd_by_handle(s_avrc_controller_a2dp_connection_handle, CommandGetMetadataTransactionLabel, ESP_AVRC_MD_ATTR_TITLE | ESP_AVRC_MD_ATTR_ARTIST | ESP_AVRC_MD_ATTR_ALBUM | ESP_AVRC_MD_ATTR_GENRE);
            esp_err_t register_err = register_for_notification(ESP_AVRC_RN_TRACK_CHANGE, NotificationTrackChangeTransactionLabel);
            return send_err == ESP_OK ? register_err : send_err;
        }

        case ESP_AVRC_RN_PLAY_POS_CHANGED: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] [NOTIFY] ESP_AVRC_RN_PLAY_POS_CHANGED - Play position changed: %"PRIu32" ms", params->play_pos);
#endif
            return register_for_notification_with_parameter(ESP_AVRC_RN_PLAY_POS_CHANGED, NotificationPlayPositionChangedTransactionLabel, NotificationTrackChangeIntervalInSeconds);
        }

        case ESP_AVRC_RN_BATTERY_STATUS_CHANGE: {
#if CONFIG_HOLIDAYTREE_BT_AVR_CT_LOG
            ESP_LOGI(BtAvrcControllerTag, "[CT] [NOTIFY] ESP_AVRC_RN_BATTERY_STATUS_CHANGE - Battery status changed - %s (0x%" PRIx32 ")", get_avrc_battery_stat_name(params->batt), (uint32_t) params->batt);
#endif
            return ESP_OK;
        }

        default: {
            ESP_LOGW(BtAvrcControllerTag, "[CT] [NOTIFY] ESP_AVRC_CT_CHANGE_NOTIFY_EVT -> Unhandled %s (0x%" PRIx8 ")", get_avrc_notification_name(event), event);
            return ESP_OK;
        }
    }
}

static esp_err_t register_for_notification(esp_avrc_rn_event_ids_t eventToRegisterFor, uint8_t transactionLabel) {
    return register_for_notification_with_parameter(eventToRegisterFor, transactionLabel, 0);
}

static esp_err_t register_for_notification_with_parameter(esp_avrc_rn_event_ids_t eventToRegisterFor, uint8_t transactionLabel, uint32_t eventParameter) {
    if (esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_TEST, &s_avrc_peer_notifications_capabilities, eventToRegisterFor)) {
        return esp_avrc_ct_send_register_notification_cmd_by_handle(s_avrc_controller_a2dp_connection_handle, transactionLabel, eventToRegisterFor, eventParameter);
    }

    return ESP_OK;
}