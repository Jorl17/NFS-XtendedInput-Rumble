/*
// clang-format off
//
//    MIT License
//    Need for Speed (Black Box, MW & newer) - Xtended Input plugin
//    Bringing native XInput to NFS
//
//    Copyright (c) 2022–2023 Lovro Plese (Xan/Tenjoin)
//    Copyright (c) 2023 Berkay Yigit <mail@berkay.link>
//
// clang-format on
*/

// Settings that the player can change in the game, through the ASI Settings interface
// (https://github.com/ThirteenAG/FusionFixUtils/tree/master/asi_settings). The "Plugins" category of
// the options menu of the MW Fusion Fix shows them on a page for this plugin, and the changes made
// there reach us through the AsiSettings_GetApi export.
//
// We describe the settings (labels, ranges, pages) in data/Settings-MW/settings.json, with the
// English texts in data/Settings-MW/text.en.json, and build both into the plugin as resources. The
// ids, ranges and defaults there must match the table below. We keep the values in
// NFS_XtendedInput.ini, which only this plugin writes. So we mark them "storage": "native" in the
// description, and ASI Settings editors outside the game do not rewrite the ini. A change from the
// menu applies at once, and we write it to the ini.

#pragma once

// MW: the right-stick camera (ChaseCamera.hpp) and the trigger haptics of the console rumble
#if defined(CUBICCAMERAMOVER_LOOKAT_CALL_ADDR) && defined(HAS_CONSOLE_RUMBLE)
#define HAS_IN_GAME_SETTINGS

#include <mutex>
#include <vector>
#include <asi_settings/asi_settings.h>

namespace InGameSettings {

enum class Kind { Bool, Float };

struct Setting {
  const char* section;
  const char* key;
  Kind        kind;
  float       minValue;
  float       maxValue;
  void*       target;  // bool* or float*, read by the code that uses the setting
};

const Setting Table[] = {
    {"Rumble", "TriggerStrength", Kind::Float, TRIGGER_STRENGTH_MIN, TRIGGER_STRENGTH_MAX, &ConsoleRumble.triggers},
    {"Camera", "Enable", Kind::Bool, 0.0f, 1.0f, &gChaseCamera.enable},
    {"Camera", "StickLookSensitivity", Kind::Float, 0.2f, 3.0f, &gChaseCamera.stickSensitivity},
    {"Camera", "InvertLook", Kind::Bool, 0.0f, 1.0f, &gChaseCamera.invertLook},
    {"Camera", "ReturnTimeout", Kind::Float, 0.0f, 10.0f, &gChaseCamera.returnTimeoutSeconds},
    {"Camera", "ReturnSpeed", Kind::Float, 0.5f, 5.0f, &gChaseCamera.returnSpeed},
    {"Camera", "ReturnOnRelease", Kind::Bool, 0.0f, 1.0f, &gChaseCamera.returnOnRelease},
    {"Camera", "OnlyAllowHorizontalStickMovement", Kind::Bool, 0.0f, 1.0f, &gChaseCamera.onlyAllowHorizontalStickMovement},
    {"Camera", "StickCurve", Kind::Float, 0.2f, 5.0f, &gChaseCamera.stickCurve},
    {"Camera", "PitchMin", Kind::Float, -80.0f, 0.0f, &gChaseCamera.pitchMin},
    {"Camera", "PitchMax", Kind::Float, 0.0f, 80.0f, &gChaseCamera.pitchMax},
    {"Camera", "RecenterOnStickClick", Kind::Bool, 0.0f, 1.0f, &gChaseCamera.recenterOnStickClick},
    {"Camera", "Debug", Kind::Bool, 0.0f, 1.0f, &gChaseCamera.debugLog},
};

struct Subscriber {
  int32_t            token;
  AsiSettingsChanged callback;
  void*              context;
};

std::mutex              Lock;  // the ini file and the subscribers
std::vector<Subscriber> Subscribers;
int32_t                 NextToken = 1;

// The setting with the id "Section.Key", case-insensitive, or NULL
const Setting* Find(const char* id) {
  if (!id) return NULL;
  for (const Setting& s : Table) {
    const size_t sectionLength = strlen(s.section);
    if (_strnicmp(id, s.section, sectionLength) == 0 && id[sectionLength] == '.' && _stricmp(id + sectionLength + 1, s.key) == 0) return &s;
  }
  return NULL;
}

// The value as the ini and the interface write it: 0 or 1, or a decimal number with at least one digit after the point
void Format(const Setting& s, char* text, size_t size) {
  if (s.kind == Kind::Bool) {
    sprintf_s(text, size, "%d", *(bool*)s.target ? 1 : 0);
    return;
  }
  sprintf_s(text, size, "%.3f", *(float*)s.target);
  char* end = text + strlen(text) - 1;
  while (end > text && *end == '0' && end[-1] != '.') *end-- = '\0';
}

// Reads a value given as text (a trailing ini comment is ignored). False when it is not a number or is out of range.
bool Parse(const Setting& s, const char* text, float& value) {
  char* end = NULL;
  value     = strtof(text, &end);
  if (end == text || !_finite(value)) return false;
  while (*end == ' ' || *end == '\t') end++;
  if (*end != '\0' && *end != ';') return false;
  if (s.kind == Kind::Bool) return value == 0.0f || value == 1.0f;
  return value >= s.minValue && value <= s.maxValue;
}

void Apply(const Setting& s, float value) {
  if (s.kind == Kind::Bool)
    *(bool*)s.target = value != 0.0f;
  else
    *(float*)s.target = value;
}

// Reads every setting of the table that the ini has. A value we cannot read keeps the default.
void ReadIni(mINI::INIStructure& ini) {
  for (const Setting& s : Table) {
    if (!ini.has(s.section) || !ini[s.section].has(s.key)) continue;
    float value = 0.0f;
    if (Parse(s, ini[s.section][s.key].c_str(), value)) Apply(s, value);
  }
}

void Notify(const char* id) {
  std::vector<Subscriber> subscribers;
  {
    std::lock_guard<std::mutex> guard(Lock);
    subscribers = Subscribers;
  }
  for (const Subscriber& sub : subscribers) sub.callback(sub.context, id);
}

int32_t ASI_SETTINGS_CALL Get(const char* id, char* value, uint32_t valueSize) {
  const Setting* s = Find(id);
  if (!s) return ASI_SETTINGS_UNKNOWN_ID;
  char text[32];
  Format(*s, text, sizeof(text));
  if (value && valueSize) strncpy_s(value, valueSize, text, _TRUNCATE);
  return (int32_t)strlen(text);
}

int32_t ASI_SETTINGS_CALL Set(const char* id, const char* value) {
  const Setting* s = Find(id);
  if (!s) return ASI_SETTINGS_UNKNOWN_ID;
  float parsed = 0.0f;
  if (!value || !Parse(*s, value, parsed)) return ASI_SETTINGS_INVALID_VALUE;
  Apply(*s, parsed);
  char text[32];
  Format(*s, text, sizeof(text));
  bool written = false;
  {
    std::lock_guard<std::mutex> guard(Lock);
    mINI::INIFile      file(cfgIniName);
    mINI::INIStructure ini;
    file.read(ini);
    // keep a comment behind the old value on the same line
    std::string& stored  = ini[s->section][s->key];
    const size_t comment = stored.find_first_of(" \t;");
    stored               = std::string(text) + (comment == std::string::npos ? "" : stored.substr(comment));
    written              = file.write(ini, true);
  }
  char msg[160];
  sprintf_s(msg, "Settings: %s.%s = %s, changed in the game%s", s->section, s->key, text, written ? "" : " (could not write the ini)");
  XInputFFB_Log(msg);
  Notify(id);
  return ASI_SETTINGS_OK;
}

int32_t ASI_SETTINGS_CALL Subscribe(AsiSettingsChanged callback, void* context) {
  if (!callback) return ASI_SETTINGS_INVALID_VALUE;
  std::lock_guard<std::mutex> guard(Lock);
  Subscribers.push_back({NextToken, callback, context});
  return NextToken++;
}

int32_t ASI_SETTINGS_CALL Unsubscribe(int32_t token) {
  std::lock_guard<std::mutex> guard(Lock);
  for (auto it = Subscribers.begin(); it != Subscribers.end(); ++it) {
    if (it->token != token) continue;
    Subscribers.erase(it);
    return ASI_SETTINGS_OK;
  }
  return ASI_SETTINGS_UNKNOWN_ID;
}

int32_t ASI_SETTINGS_CALL Reload() {
  {
    std::lock_guard<std::mutex> guard(Lock);
    mINI::INIFile      file(cfgIniName);
    mINI::INIStructure ini;
    file.read(ini);
    ReadIni(ini);
  }
  for (const Setting& s : Table) {
    char id[96];
    sprintf_s(id, "%s.%s", s.section, s.key);
    Notify(id);
  }
  return ASI_SETTINGS_OK;
}

int32_t ASI_SETTINGS_CALL GetState(const char* id, char* reason, uint32_t reasonSize) {
  if (!Find(id)) return ASI_SETTINGS_UNKNOWN_ID;
  if (reason && reasonSize) reason[0] = '\0';
  return 0;
}

const AsiSettingsApi Api = {
    sizeof(AsiSettingsApi), ASI_SETTINGS_VERSION, "NFS_XtendedInput", Get, Set, NULL, NULL, Subscribe, Unsubscribe, Reload, GetState,
};

}  // namespace InGameSettings

extern "C" __declspec(dllexport) const AsiSettingsApi* ASI_SETTINGS_CALL AsiSettings_GetApi(uint32_t) { return &InGameSettings::Api; }

#endif  // CUBICCAMERAMOVER_LOOKAT_CALL_ADDR && HAS_CONSOLE_RUMBLE
