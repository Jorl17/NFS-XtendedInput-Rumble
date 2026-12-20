/*
// clang-format off
//
//    Xtended Input NG - native gamepad support for the PC versions of Need for Speed games
//    Continues xan1242's NFS-XtendedInput and NFSU-XtendedInput
//
//    MIT License
//
//    Copyright (c) 2026 Pro-Tweaker
//
// clang-format on
*/

// Right-stick orbit of the chase camera in Most Wanted. The orbit itself (offsets around the car,
// the return behind the car, the right-stick axes that driving actions already use) is the Carbon
// chase camera of Xtended Input NG (src/input/ChaseCamera.cpp), ported to MW.
//
// CubicCameraMover::Update ends with a call to eCreateLookAtMatrix(out, from, to, up), where `from`
// is the position of the chase camera and `to` the point on the car that it looks at. We replace that
// call and move `from` around the car by the yaw and pitch the player gave with the right stick, at
// the distance from the car that the game chose. We also replace the Update slot of the vtable of
// the mover, to know which mover is updating and to read its view mode and look-behind flag. Neither
// hook changes the bytes around it in the game code, so the patterns of other plugins still match.
//
// Fusion Fix hooks the same call for its own free look (mouse and DirectInput sticks). Its hook is
// installed after ours and passes the call on to ours, so both would turn the camera. We only turn
// it while the CAMERA.FreeLook setting of Fusion Fix is off, and we read that setting through the
// ASI Settings interface of Fusion Fix.

#pragma once

#ifdef CUBICCAMERAMOVER_LOOKAT_CALL_ADDR

#include <math.h>
#include <psapi.h>
#include <asi_settings/asi_settings.h>
#pragma comment(lib, "psapi.lib")

struct ChaseCameraConfig {
  bool  enable                           = true;
  float stickSensitivity                 = 1.0f;  // degrees per frame (at 60 fps) at full deflection
  float returnTimeoutSeconds             = 3.0f;  // idle time before the camera drifts back behind the car
  float returnSpeed                      = 2.0f;
  bool  invertLook                       = false;
  bool  onlyAllowHorizontalStickMovement = false;
  bool  returnOnRelease                  = false;  // swing straight back as soon as the stick is released
  float stickCurve                       = 1.0f;   // 1 = linear, >1 = finer control near the centre
  float pitchMin                         = -30.0f; // degrees below / above the game's own camera height
  float pitchMax                         = 60.0f;
  bool  recenterOnStickClick             = true;   // pressing the right stick resets the camera (only if that button has no other binding)
  bool  debugLog                         = false;  // once a second: view mode, stick and offsets
};

ChaseCameraConfig gChaseCamera;

namespace ChaseCamera {

struct Vec3 {
  float x, y, z;
};
struct Mat4 {
  float m[16];
};

// The view modes of CubicCameraMover that are chase cameras (close and far). Bumper and hood stay fixed.
inline bool IsChaseMode(uint32_t mode) { return mode == 2 || mode == 3; }

constexpr float DEG2RAD          = 0.0174533f;
constexpr float CarMoveThreshold = 0.5f;
constexpr const char* FusionFixPluginId = "NFSMostWanted.FusionFix";

void(__thiscall* OriginalUpdate)(void*, float)                       = NULL;
void(__cdecl* OriginalLookAt)(Mat4*, Vec3*, Vec3*, Vec3*)            = NULL;

// the mover whose Update is running, and the frame time it was given
void* UpdatingMover = NULL;
float UpdateSeconds = 0.0f;

float YawOffset       = 0.0f;  // degrees from the game's own camera
float PitchOffset     = 0.0f;
float IdleTimer       = 0.0f;
Vec3  PrevCarPos      = {0, 0, 0};
bool  PrevCarPosValid = false;
float CarSpeed2D      = 0.0f;
int   LastMode        = -1;
bool  ClickWasDown    = false;

float LerpAngleDeg(float from, float to, float t) {
  float diff = to - from;
  while (diff > 180.0f) diff -= 360.0f;
  while (diff < -180.0f) diff += 360.0f;
  return from + diff * t;
}

void Logf(const char* format, ...) {
  char    msg[256];
  va_list args;
  va_start(args, format);
  vsprintf_s(msg, format, args);
  va_end(args);
  XInputFFB_Log(msg);
}

// Which right-stick axes a driving action already uses (shifting is on the vertical axis by default).
// Those axes do not orbit the camera.
void RightStickAxesInUse(bool& horizontal, bool& vertical, bool& click) {
  horizontal = vertical = click = false;
  for (int i = 0; i < MAX_ACTIONID; i++) {
    ActionID a = (ActionID)i;
    if (bIsActionFrontEnd(a) || bIsActionDebug(a)) continue;
    const WORD binds[] = {XInputBindings_PRIMARY[i], XInputBindings_SECONDARY[i]};
    for (WORD bind : binds) {
      switch (bind) {
        case XINPUT_GAMEPAD_RIGHT_THUMB:
          click = true;
          break;
        case XINPUT_GAMEPAD_RS_X_CONFIGDEF:
        case XINPUT_GAMEPAD_RS_LEFT_CONFIGDEF:
        case XINPUT_GAMEPAD_RS_RIGHT_CONFIGDEF:
          horizontal = true;
          break;
        case XINPUT_GAMEPAD_RS_Y_CONFIGDEF:
        case XINPUT_GAMEPAD_RS_UP_CONFIGDEF:
        case XINPUT_GAMEPAD_RS_DOWN_CONFIGDEF:
          vertical = true;
          break;
        default:
          break;
      }
    }
  }
}

// The runtime settings table of Fusion Fix, or NULL when it is not loaded. We match it by its plugin id.
const AsiSettingsApi* FindFusionFix() {
  HMODULE self = NULL;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&FindFusionFix, &self);
  HMODULE modules[512];
  DWORD   needed = 0;
  if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) return NULL;
  const DWORD count = needed / sizeof(HMODULE) < 512 ? needed / sizeof(HMODULE) : 512;
  for (DWORD i = 0; i < count; i++) {
    if (modules[i] == self) continue;
    AsiSettingsGetApi getApi = (AsiSettingsGetApi)GetProcAddress(modules[i], ASI_SETTINGS_EXPORT_NAME);
    if (!getApi) continue;
    const AsiSettingsApi* api = getApi(ASI_SETTINGS_VERSION);
    if (!ASI_SETTINGS_API_COMPATIBLE(api) || !api->pluginId || _stricmp(api->pluginId, FusionFixPluginId) != 0) continue;
    return api;
  }
  return NULL;
}

// Whether the free look of Fusion Fix is on. We ask Fusion Fix once a second, because its setting can
// change in its menu while the game runs. We log every change of the answer.
bool FusionFixFreeLookOn(float dt) {
  static bool                  searched = false;
  static const AsiSettingsApi* api      = NULL;
  static float                 sinceAsk = 1.0f;
  static int                   last     = -1;
  if (!searched) {
    searched = true;
    api      = FindFusionFix();
  }
  if (!api) return false;
  sinceAsk += dt;
  if (last >= 0 && sinceAsk < 1.0f) return last == 1;
  sinceAsk = 0.0f;
  char value[16] = {};
  const int on   = api->Get("CAMERA.FreeLook", value, sizeof(value)) >= 0 && atoi(value) != 0;
  if (on != last) {
    if (on)
      Logf("ChaseCamera: Fusion Fix FreeLook is on, so our right-stick camera stays off. Turn FreeLook off in Fusion Fix to use it.");
    else
      Logf("ChaseCamera: Fusion Fix FreeLook is off, our right-stick camera is active.");
  }
  last = on;
  return on == 1;
}

void Reset() {
  YawOffset = PitchOffset = IdleTimer = 0.0f;
  PrevCarPosValid                    = false;
}

void __cdecl LookAtHook(Mat4* out, Vec3* from, Vec3* to, Vec3* up) {
  void* mover = UpdatingMover;
  if (!mover || !gChaseCamera.enable) {
    Reset();
    return OriginalLookAt(out, from, to, up);
  }
  const float   dt         = UpdateSeconds > 0.0f ? (UpdateSeconds < 0.1f ? UpdateSeconds : 0.1f) : 0.0f;  // a hitch must not fling the camera
  const uint32_t mode      = *(uint32_t*)((uint8_t*)mover + CUBICCAMERAMOVER_VIEWMODE_OFFSET);
  const uint8_t lookBehind = *(uint8_t*)((uint8_t*)mover + CUBICCAMERAMOVER_LOOKBEHIND_OFFSET);

  if ((int)mode != LastMode) {
    LastMode = (int)mode;
    Logf("ChaseCamera: view mode %u (%s)", (unsigned)mode, IsChaseMode(mode) ? "chase camera, the right stick orbits it" : "not a chase camera, fixed");
    Reset();
  }

  if (lookBehind || !IsChaseMode(mode) || FusionFixFreeLookOn(dt)) {
    Reset();
    return OriginalLookAt(out, from, to, up);
  }

  if (PrevCarPosValid && dt > 0.0f) {
    float cdx = to->x - PrevCarPos.x, cdy = to->y - PrevCarPos.y;
    CarSpeed2D = sqrtf(cdx * cdx + cdy * cdy) / dt;
  }
  PrevCarPos      = *to;
  PrevCarPosValid = true;

  // right stick after our deadzone, -1..1 (stick right = +X, up = +Y)
  const XINPUT_GAMEPAD& pad    = g_Controllers[0].state.Gamepad;
  float                 stickX = -(float)pad.sThumbRX / 32767.0f;
  float                 stickY = -(float)pad.sThumbRY / 32767.0f;
  bool                  horizontalInUse = false, verticalInUse = false, clickInUse = false;
  RightStickAxesInUse(horizontalInUse, verticalInUse, clickInUse);
  if (horizontalInUse) stickX = 0.0f;
  if (verticalInUse || gChaseCamera.onlyAllowHorizontalStickMovement) stickY = 0.0f;

  // response curve (after the deadzone): finer control near the centre when > 1
  if (gChaseCamera.stickCurve != 1.0f) {
    stickX = copysignf(powf(fabsf(stickX), gChaseCamera.stickCurve), stickX);
    stickY = copysignf(powf(fabsf(stickY), gChaseCamera.stickCurve), stickY);
  }

  // right stick click recentres, unless that button is used by an action
  const bool clickDown = (pad.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
  if (gChaseCamera.recenterOnStickClick && !clickInUse && clickDown && !ClickWasDown) YawOffset = PitchOffset = IdleTimer = 0.0f;
  ClickWasDown = clickDown;

  if (gChaseCamera.debugLog) {
    static DWORD lastLog = 0;
    DWORD        now     = GetTickCount();
    if (now - lastLog > 1000) {
      lastLog = now;
      Logf("ChaseCamera: mode=%u stick=(%.2f, %.2f) axesInUse(h=%d v=%d) offsets=(%.1f, %.1f)", (unsigned)mode, stickX, stickY, (int)horizontalInUse,
           (int)verticalInUse, YawOffset, PitchOffset);
    }
  }

  const bool hasInput    = fabsf(stickX) > 0.01f || fabsf(stickY) > 0.01f;
  const bool carIsMoving = CarSpeed2D > CarMoveThreshold;

  if (hasInput) {
    const float frames = dt * 60.0f;  // sensitivity is per frame at 60 fps
    YawOffset += stickX * gChaseCamera.stickSensitivity * frames;
    PitchOffset += stickY * gChaseCamera.stickSensitivity * frames * (gChaseCamera.invertLook ? -1.0f : 1.0f);
    IdleTimer = 0.0f;
  } else {
    IdleTimer += dt;
    const bool returnNow = gChaseCamera.returnOnRelease || (IdleTimer >= gChaseCamera.returnTimeoutSeconds && carIsMoving);
    if (returnNow) {
      float blend = 1.0f - expf(-gChaseCamera.returnSpeed * dt);
      YawOffset   = LerpAngleDeg(YawOffset, 0.0f, blend);
      PitchOffset = PitchOffset + (0.0f - PitchOffset) * blend;
      if (fabsf(YawOffset) < 0.3f && fabsf(PitchOffset) < 0.3f) YawOffset = PitchOffset = 0.0f;
    }
  }

  if (YawOffset == 0.0f && PitchOffset == 0.0f) return OriginalLookAt(out, from, to, up);

  PitchOffset = clampf(PitchOffset, gChaseCamera.pitchMin, gChaseCamera.pitchMax);

  // spherical coordinates of the game's camera around the car, then apply the offsets
  float dx = from->x - to->x, dy = from->y - to->y, dz = from->z - to->z;
  float dist   = sqrtf(dx * dx + dy * dy + dz * dz);
  float dist2D = sqrtf(dx * dx + dy * dy);
  float yaw    = atan2f(dy, dx) + YawOffset * DEG2RAD;
  float pitch  = clampf(atan2f(dz, dist2D) + PitchOffset * DEG2RAD, -1.39626f, 1.39626f);  // ~80 degrees, avoids gimbal lock

  from->x = to->x + dist * cosf(pitch) * cosf(yaw);
  from->y = to->y + dist * cosf(pitch) * sinf(yaw);
  from->z = to->z + dist * sinf(pitch);
  return OriginalLookAt(out, from, to, up);
}

void __fastcall UpdateHook(void* mover, void*, float seconds) {
  UpdatingMover = mover;
  UpdateSeconds = seconds;
  OriginalUpdate(mover, seconds);
  UpdatingMover = NULL;
}

}  // namespace ChaseCamera

// The module whose code is at `address`, or NULL
HMODULE ModuleAt(uintptr_t address) {
  HMODULE module = NULL;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)address, &module);
  return module;
}

// Installs the hooks when the game code is the one we know. Logs and does nothing otherwise. The look-at call may
// already lead to another plugin: Fusion Fix loads before us (the ASI loader loads plugins in name order) and hooks
// the same call for its own free look. Then we call its function in place of the game's, so both stay in the chain.
void InstallChaseCamera() {
  using namespace ChaseCamera;
  const uintptr_t slot      = *(uintptr_t*)CUBICCAMERAMOVER_UPDATE_VT_ADDR;
  const uint8_t   opcode    = *(uint8_t*)CUBICCAMERAMOVER_LOOKAT_CALL_ADDR;
  const uintptr_t target    = CUBICCAMERAMOVER_LOOKAT_CALL_ADDR + 5 + *(int32_t*)(CUBICCAMERAMOVER_LOOKAT_CALL_ADDR + 1);
  const HMODULE   game      = GetModuleHandleA(NULL);
  const HMODULE   targetMod = ModuleAt(target);
  const bool      otherPlugin = targetMod != NULL && targetMod != game && targetMod != ModuleAt((uintptr_t)&InstallChaseCamera);
  if (slot != CUBICCAMERAMOVER_UPDATE_ADDR || opcode != 0xE8 || (target != ECREATELOOKATMATRIX_ADDR && !otherPlugin)) {
    Logf("ChaseCamera: game code not recognised (Update slot %08X, look-at call %02X to %08X), the right-stick camera is off", (unsigned)slot,
         (unsigned)opcode, (unsigned)target);
    return;
  }
  if (otherPlugin) {
    char name[MAX_PATH] = "";
    GetModuleFileNameA(targetMod, name, MAX_PATH);
    const char* file = strrchr(name, '\\');
    Logf("ChaseCamera: the look-at call already goes to %s; we call it in place of the game's function", file ? file + 1 : name);
  }
  OriginalUpdate = (void(__thiscall*)(void*, float))slot;
  injector::WriteMemory<uintptr_t>(CUBICCAMERAMOVER_UPDATE_VT_ADDR, (uintptr_t)&UpdateHook, true);
  OriginalLookAt = (void(__cdecl*)(Mat4*, Vec3*, Vec3*, Vec3*))injector::MakeCALL(CUBICCAMERAMOVER_LOOKAT_CALL_ADDR, &LookAtHook, true).get_raw<void>();
  Logf("ChaseCamera: installed (%s, stick sensitivity %.2f, invert %d)", gChaseCamera.enable ? "on" : "off in the ini", gChaseCamera.stickSensitivity,
       (int)gChaseCamera.invertLook);
}

#endif  // CUBICCAMERAMOVER_LOOKAT_CALL_ADDR
