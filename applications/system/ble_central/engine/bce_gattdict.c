#include "bce_gattdict.h"
#include <stdio.h>
#include <string.h>

static uint16_t u16(const uint8_t* uuid, uint8_t len) {
    return (len == 2) ? (uint16_t)(uuid[0] | (uuid[1] << 8)) : 0xFFFF;
}

const char* bce_gatt_service_name(const uint8_t* uuid, uint8_t len) {
    switch(u16(uuid, len)) {
    case 0x1800: return "Generic Access";
    case 0x1801: return "Generic Attribute";
    case 0x1805: return "Current Time";
    case 0x1809: return "Health Thermometer";
    case 0x180A: return "Device Information";
    case 0x180D: return "Heart Rate";
    case 0x180F: return "Battery";
    case 0x1810: return "Blood Pressure";
    case 0x1812: return "Human Interface Device";
    case 0x1816: return "Cycling Speed and Cadence";
    case 0x1818: return "Cycling Power";
    case 0x1819: return "Location and Navigation";
    case 0x181A: return "Environmental Sensing";
    case 0x181C: return "User Data";
    case 0x1822: return "Pulse Oximeter";
    case 0x183A: return "Insulin Delivery";
    case 0xFE59: return "Nordic DFU (firmware update)";
    case 0xFD6F: return "Exposure Notification";
    case 0xFEED:
    case 0xFEEC: return "Tile Tracker";
    case 0xFEF3: return "Google Fast Pair";
    default: return NULL;
    }
}

const char* bce_gatt_service_meaning(const uint8_t* uuid, uint8_t len) {
    switch(u16(uuid, len)) {
    case 0x1800: return "Standard device name and appearance.";
    case 0x1801: return "Signals when the GATT table changes.";
    case 0x1805: return "Exposes the device's current time.";
    case 0x1809: return "Thermometer readings.";
    case 0x180A: return "Maker, model, firmware and serial details.";
    case 0x180D: return "Live heart-rate measurements.";
    case 0x180F: return "Remaining battery level.";
    case 0x1810: return "Blood-pressure measurements.";
    case 0x1812: return "Keyboard/mouse/controller input reports.";
    case 0x1816: return "Bike speed and cadence data.";
    case 0x1818: return "Bike power-meter data.";
    case 0x1819: return "GPS/location and navigation data.";
    case 0x181A: return "Environmental sensors (temp/humidity/etc).";
    case 0x1822: return "Blood-oxygen (SpO2) readings.";
    case 0xFE59: return "Over-the-air firmware update interface.";
    case 0xFD6F: return "Contact-tracing beacon.";
    case 0xFEED:
    case 0xFEEC: return "Tile item-finder beacon.";
    case 0xFEF3: return "Google Fast Pair / Find My Device.";
    default: return NULL;
    }
}

const char* bce_gatt_char_name(const uint8_t* uuid, uint8_t len) {
    switch(u16(uuid, len)) {
    case 0x2A00: return "Device Name";
    case 0x2A01: return "Appearance";
    case 0x2A04: return "Preferred Connection Parameters";
    case 0x2A05: return "Service Changed";
    case 0x2A19: return "Battery Level";
    case 0x2A23: return "System ID";
    case 0x2A24: return "Model Number";
    case 0x2A25: return "Serial Number";
    case 0x2A26: return "Firmware Revision";
    case 0x2A27: return "Hardware Revision";
    case 0x2A28: return "Software Revision";
    case 0x2A29: return "Manufacturer Name";
    case 0x2A2B: return "Current Time";
    case 0x2A37: return "Heart Rate Measurement";
    case 0x2A38: return "Body Sensor Location";
    case 0x2A50: return "PnP ID";
    case 0x2A6E: return "Temperature";
    case 0x2A6F: return "Humidity";
    case 0x2A4A: return "HID Information";
    case 0x2A4B: return "HID Report Map";
    case 0x2A4D: return "HID Report";
    case 0x2A4E: return "HID Protocol Mode";
    default: return NULL;
    }
}

const char* bce_gatt_char_meaning(const uint8_t* uuid, uint8_t len) {
    switch(u16(uuid, len)) {
    case 0x2A00: return "The device's advertised name.";
    case 0x2A01: return "Icon/category the device reports as.";
    case 0x2A05: return "Notifies clients the GATT table changed.";
    case 0x2A19: return "Battery charge 0-100%.";
    case 0x2A23: return "Manufacturer + unique device identifier.";
    case 0x2A24: return "Model number string.";
    case 0x2A25: return "Unique per-unit serial number.";
    case 0x2A26: return "Running firmware version.";
    case 0x2A27: return "Hardware revision.";
    case 0x2A28: return "Software version.";
    case 0x2A29: return "Maker/brand name.";
    case 0x2A50: return "USB-style vendor and product IDs.";
    case 0x2A37: return "Beats-per-minute stream.";
    case 0x2A4D: return "Raw HID input/output report.";
    default: return NULL;
    }
}

static const char* appearance_category(uint16_t appearance) {
    switch(appearance >> 6) { /* top bits = category */
    case 1: return "Phone";
    case 2: return "Computer";
    case 3: return "Watch";
    case 4: return "Clock";
    case 5: return "Display";
    case 6: return "Remote Control";
    case 7: return "Eye-glasses";
    case 8: return "Tag";
    case 9: return "Keyring";
    case 10: return "Media Player";
    case 11: return "Barcode Scanner";
    case 12: return "Thermometer";
    case 13: return "Heart Rate Sensor";
    case 14: return "Blood Pressure";
    case 15: return "Human Interface Device";
    case 16: return "Glucose Meter";
    case 17: return "Running/Walking Sensor";
    case 18: return "Cycling";
    case 49: return "Pulse Oximeter";
    case 51: return "Weight Scale";
    case 64: return "Earbuds/Headset";
    default: return "Unknown";
    }
}

static bool is_string_char(uint16_t u) {
    switch(u) {
    case 0x2A00: /* name */
    case 0x2A24: /* model */
    case 0x2A25: /* serial */
    case 0x2A26: /* fw */
    case 0x2A27: /* hw */
    case 0x2A28: /* sw */
    case 0x2A29: /* manufacturer */
        return true;
    default:
        return false;
    }
}

bool bce_gatt_decode_value(
    const uint8_t* char_uuid,
    uint8_t uuid_len,
    const uint8_t* val,
    uint8_t val_len,
    char* out,
    size_t out_size) {
    if(out_size == 0) return false;
    uint16_t u = u16(char_uuid, uuid_len);

    if(is_string_char(u)) {
        size_t j = 0;
        for(uint8_t i = 0; i < val_len && j < out_size - 1; i++) {
            char ch = (char)val[i];
            out[j++] = (ch >= 0x20 && ch < 0x7F) ? ch : '.';
        }
        out[j] = '\0';
        return true;
    }

    switch(u) {
    case 0x2A19: /* Battery Level */
        if(val_len < 1) return false;
        snprintf(out, out_size, "%u%%", val[0]);
        return true;
    case 0x2A01: { /* Appearance */
        if(val_len < 2) return false;
        uint16_t ap = (uint16_t)(val[0] | (val[1] << 8));
        snprintf(out, out_size, "%s (0x%04X)", appearance_category(ap), ap);
        return true;
    }
    case 0x2A50: /* PnP ID: source(1) vid(2) pid(2) ver(2) */
        if(val_len < 7) return false;
        snprintf(
            out, out_size, "src %u vid 0x%04X pid 0x%04X ver 0x%04X",
            val[0], (uint16_t)(val[1] | (val[2] << 8)), (uint16_t)(val[3] | (val[4] << 8)),
            (uint16_t)(val[5] | (val[6] << 8)));
        return true;
    case 0x2A23: { /* System ID: 8 bytes */
        if(val_len < 8) return false;
        snprintf(
            out, out_size, "%02X%02X%02X%02X%02X%02X%02X%02X", val[0], val[1], val[2], val[3],
            val[4], val[5], val[6], val[7]);
        return true;
    }
    default:
        return false;
    }
}
