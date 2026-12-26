// Zigbee2MQTT external converter for the Media Knob's Zigbee side channel
// (common/zigbee.yaml). Without it Z2M builds a generic definition with
// numbered names ("analog_input_2", "3") and exposes DAC Unmute as a switch.
//
// Endpoints, as ESPHome numbers them:
//   1  Battery Voltage (analog input), Boot Button (binary input),
//      DAC Unmute (binary output; not exposed here)
//   2  Battery % (analog input), USB Power (binary input)
//   3  Wake (on/off): HA turns it on, the knob wakes and turns it off again
//
// Install: copy to Z2M's data folder under external_converters/, or upload
// it in the Z2M frontend (Settings, Dev console, External converters).

import * as exposes from "zigbee-herdsman-converters/lib/exposes";

const e = exposes.presets;
const ea = exposes.access;

const onOff = (v) => (v === true || v === 1 ? "ON" : "OFF");

const fzAnalog = {
    cluster: "genAnalogInput",
    type: ["attributeReport", "readResponse"],
    convert: (model, msg) => {
        const v = msg.data.presentValue;
        if (typeof v !== "number") return;
        // ESPHome sends NaN for Battery % while on USB: unknown in HA.
        if (msg.endpoint.ID === 2) return {battery: Number.isNaN(v) ? null : Math.round(v)};
        if (Number.isNaN(v)) return;
        if (msg.endpoint.ID === 1) return {voltage: Math.round(v * 100) / 100};
    },
};

const fzBinary = {
    cluster: "genBinaryInput",
    type: ["attributeReport", "readResponse"],
    convert: (model, msg) => {
        const v = msg.data.presentValue;
        if (v === undefined) return;
        if (msg.endpoint.ID === 2) return {usb_power: v === true || v === 1};
    },
};

const fzWake = {
    cluster: "genOnOff",
    type: ["attributeReport", "readResponse"],
    convert: (model, msg) => {
        if (msg.endpoint.ID === 3 && msg.data.onOff !== undefined) return {wake: onOff(msg.data.onOff)};
    },
};

const tzWake = {
    key: ["wake"],
    convertSet: async (entity, key, value, meta) => {
        const on = String(value).toUpperCase() === "ON";
        await meta.device.getEndpoint(3).command("genOnOff", on ? "on" : "off", {}, {disableDefaultResponse: true});
        return {state: {wake: on ? "ON" : "OFF"}};
    },
    convertGet: async (entity, key, meta) => {
        await meta.device.getEndpoint(3).read("genOnOff", ["onOff"]);
    },
};

const tzRead = {
    key: ["voltage", "battery", "usb_power"],
    convertGet: async (entity, key, meta) => {
        const ep = meta.device.getEndpoint(key === "voltage" ? 1 : 2);
        await ep.read(key === "usb_power" ? "genBinaryInput" : "genAnalogInput", ["presentValue"]);
    },
};

export default {
    zigbeeModel: ["taiji-knob"],
    model: "media-knob",
    vendor: "ESPHome",
    description: "Media Knob (Zigbee side channel)",
    fromZigbee: [fzAnalog, fzBinary, fzWake],
    toZigbee: [tzWake, tzRead],
    exposes: [
        e.numeric("voltage", ea.STATE_GET).withUnit("V").withDescription("Battery voltage"),
        e.battery().withAccess(ea.STATE_GET),
        e.binary("usb_power", ea.STATE_GET, true, false).withDescription("Running on USB power"),
        e.binary("wake", ea.ALL, "ON", "OFF").withDescription("Wake the knob (it turns this off again)"),
    ],
};
