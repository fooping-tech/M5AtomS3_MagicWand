/*
 * Optional BLE GATT service (CONFIG_APP_BLE).
 *
 * Service   7a1e0001-5a1d-4e2b-9c43-6d61676963aa  "Magic Wand"
 * Result    7a1e0002-5a1d-4e2b-9c43-6d61676963aa  read + notify, 8 bytes LE:
 *             u8  gesture id (model class index)
 *             u8  confidence [%]
 *             u16 inference time [us] (saturated at 65535)
 *             u32 event number (confirmed gestures)
 *
 * SPDX-License-Identifier: MIT
 */
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include "app.h"

LOG_MODULE_REGISTER(ble, CONFIG_APP_LOG_LEVEL);

#define WAND_UUID(n) BT_UUID_128_ENCODE(0x7a1e0000 + (n), 0x5a1d, 0x4e2b, 0x9c43, 0x6d61676963aa)

static const struct bt_uuid_128 svc_uuid = BT_UUID_INIT_128(WAND_UUID(1));
static const struct bt_uuid_128 res_uuid = BT_UUID_INIT_128(WAND_UUID(2));

static uint8_t payload[8];
static bool notify_on;

static ssize_t read_res(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			uint16_t len, uint16_t offset)
{
	return bt_gatt_attr_read(conn, attr, buf, len, offset, payload, sizeof(payload));
}

static void ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);
	notify_on = (value == BT_GATT_CCC_NOTIFY);
}

BT_GATT_SERVICE_DEFINE(wand_svc, BT_GATT_PRIMARY_SERVICE(&svc_uuid),
		       BT_GATT_CHARACTERISTIC(&res_uuid.uuid, BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
					      BT_GATT_PERM_READ, read_res, NULL, NULL),
		       BT_GATT_CCC(ccc_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE));

static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, WAND_UUID(1)),
};

static const struct bt_data sd[] = {
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

static void adv_start(void)
{
	int err = bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));

	if (err && err != -EALREADY) {
		LOG_ERR("advertising failed (%d)", err);
	}
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	ARG_UNUSED(conn);
	LOG_INF("BLE disconnected (0x%02x)", reason);
}

static void recycled(void)
{
	adv_start();
}

BT_CONN_CB_DEFINE(conn_cbs) = {
	.disconnected = disconnected,
	.recycled = recycled,
};

int ble_module_init(void)
{
	int err = bt_enable(NULL);

	if (err) {
		LOG_ERR("bt_enable failed (%d)", err);
		return err;
	}
	adv_start();
	LOG_INF("BLE advertising as \"%s\"", CONFIG_BT_DEVICE_NAME);
	return 0;
}

void ble_notify_result(uint8_t gesture, uint8_t confidence, uint32_t infer_us, uint32_t event_no)
{
	payload[0] = gesture;
	payload[1] = confidence;
	sys_put_le16((uint16_t)MIN(infer_us, 0xFFFFU), &payload[2]);
	sys_put_le32(event_no, &payload[4]);
	if (notify_on) {
		bt_gatt_notify(NULL, &wand_svc.attrs[1], payload, sizeof(payload));
	}
}
