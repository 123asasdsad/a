// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// The board has a fixed internal capture route and a separate internal
// speaker route. DisplayPort has its own device, not a selectable route.
// This descriptor does not start the DSP or advertise a wake-word engine.
namespace opd_source {
constexpr uint32_t sourceID(bool input) {
    return input ? 0x696d6963u : 0x6973706bu; // imic, ispk
}
inline bool number(OSDictionary *dict, const char *key, uint32_t value) {
    OSNumber *n = OSNumber::withNumber(value, 32);
    if (!n) return false;
    bool ok = dict->setObject(key, n);
    n->release();
    return ok;
}
inline OSDictionary *make(bool input) {
    OSDictionary *control = OSDictionary::withCapacity(10);
    OSArray *items = OSArray::withCapacity(1);
    OSDictionary *item = OSDictionary::withCapacity(3);
    OSString *label = OSString::withCString(input ? "OPD Built-in Microphone" : "OPD Built-in Speakers");
    const uint32_t id = sourceID(input);
    bool ok = control && items && item && label &&
        number(item, "value", id) && number(item, "kind", 0) &&
        item->setObject("name", label) && items->setObject(item) &&
        number(control, "control ID", 3) &&
        number(control, "base class", 0x736c6374u) && // slct
        number(control, "class", 0x64737263u) &&      // dsrc
        number(control, "scope", input ? 0x696e7074u : 0x6f757470u) &&
        number(control, "element", 0) && number(control, "variant", 0) &&
        number(control, "value", id) &&
        control->setObject("read only", kOSBooleanTrue) &&
        control->setObject("name", label) && control->setObject("selectors", items);
    OSSafeReleaseNULL(label);
    OSSafeReleaseNULL(item);
    OSSafeReleaseNULL(items);
    if (!ok) { OSSafeReleaseNULL(control); }
    return control;
}
}
