/* Stock 0x2739c: names for diagnostic output, no change to command dispatch. */
#include "stock_usb_transport.h"

const char *stock_feature_name(uint32_t command)
{
    switch (command) {
    case 0x80: return "ID_SET_DIGITAL_MAPPINGS";
    case 0x81: return "ID_CLEAR_DIGITAL_MAPPINGS";
    case 0x82: return "ID_GET_DIGITAL_MAPPINGS";
    case 0x83: return "ID_GET_ATTRIBUTES_VALUES";
    case 0x84: return "ID_GET_ATTRIBUTE_LABEL";
    case 0x85: return "ID_SET_DEFAULT_DIGITAL_MAPPINGS";
    case 0x86: return "ID_FACTORY_RESET";
    case 0x87: return "ID_SET_SETTINGS_VALUES";
    case 0x88: return "ID_CLEAR_SETTINGS_VALUES";
    case 0x89: return "ID_GET_SETTINGS_VALUES";
    case 0x8a: return "ID_GET_SETTING_LABEL";
    case 0x8b: return "ID_GET_SETTINGS_MAXS";
    case 0x8c: return "ID_GET_SETTINGS_DEFAULTS";
    case 0x8d: return "ID_SET_CONTROLLER_MODE";
    case 0x8e: return "ID_LOAD_DEFAULT_SETTINGS";
    case 0x8f: return "ID_TRIGGER_HAPTIC_PULSE";
    case 0x90: return "ID_REBOOT_INTO_ISP";
    case 0x91: return "ID_FIRMWARE_UPDATE_START";
    case 0x92: return "ID_FIRMWARE_UPDATE_DATA";
    case 0x93: return "ID_FIRMWARE_UPDATE_COMPLETE";
    case 0x94: return "ID_FIRMWARE_UPDATE_ACK";
    case 0x95: return "ID_FIRMWARE_UPDATE_REBOOT";
    case 0x96: return "ID_SET_PRNG_ENTROPY";
    case 0x97: return "ID_RADIO_FW_UPDATE_START";
    case 0x98: return "ID_RADIO_FW_UPDATE_DATA";
    case 0x99: return "ID_RADIO_FW_UPDATE_COMPLETE";
    case 0x9a: return "ID_RADIO_EMC_TEST";
    case 0x9b: return "ID_RADIO_ENABLE_TEST_MODE";
    case 0x9c: return "ID_RADIO_DISABLE_TEST_MODE";
    case 0x9d: return "ID_RADIO_TEST_ENABLE_CW";
    case 0x9e: return "ID_RADIO_TEST_DISABLE_CW";
    case 0x9f: return "ID_TURN_OFF_CONTROLLER";
    case 0xa0: return "ID_SET_BOARD_REVISION";
    case 0xa1: return "ID_GET_DEVICE_INFO";
    case 0xa2: return "ID_DONGLE_RESERVED_0";
    case 0xa3: return "ID_DONGLE_RESERVED_1";
    case 0xa4: return "ID_DONGLE_RESERVED_2";
    case 0xa5: return "ID_DONGLE_RESERVED_3";
    case 0xa6: return "ID_DONGLE_RESERVED_4";
    case 0xa7: return "ID_CALIBRATE_TRACKPADS";
    case 0xa8: return "unknown";
    case 0xa9: return "ID_SET_SERIAL_NUMBER";
    case 0xaa: return "ID_GET_TRACKPAD_CALIBRATION";
    case 0xab: return "ID_GET_TRACKPAD_FACTORY_CALIBRATION";
    case 0xac: return "ID_GET_TRACKPAD_RAW_DATA";
    case 0xad: return "ID_ENABLE_PAIRING";
    case 0xae: return "ID_GET_STRING_ATTRIBUTE";
    case 0xaf: return "ID_RADIO_ERASE_RECORDS";
    case 0xb0: return "ID_RADIO_WRITE_RECORD";
    case 0xb1: return "ID_SET_DONGLE_SETTING";
    case 0xb2: return "unknown";
    case 0xb3: return "unknown";
    case 0xb4: return "unknown";
    case 0xb5: return "ID_RADIO_SET_MODE";
    case 0xb6: return "ID_RADIO_GET_MODE";
    default: return "unknown";
    }
}
