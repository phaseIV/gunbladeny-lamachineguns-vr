#pragma once
// What the speed test and the app share: the settings and an input system without devices
#include "Inputs/Input.h"
#include "Inputs/InputSystem.h"
#include "Util/NewConfig.h"
#include "Model3/Model3.h"
#include <algorithm>
#include <cmath>
#include <string>

// L.A. Machineguns takes the range of its guns from its settings, where a new machine has none: the sights then stay
// in the middle. On a cabinet that is done once with AIM SET in the test menu. These are the game's default settings
// after that, for guns that go from 0 to 255 (words 19-22, and in the second copy 48-51). Call before Reset().
inline void CalibrateGuns(CModel3 &machine)
{
  static const UINT16 calibrated[64] = {
    0x4d33, 0x5345, 0x4741, 0x582f, 0xa310, 0x0470, 0x0002, 0x0401, 0x0101, 0x0101, 0x0101, 0x0000, 0x0101, 0x0100, 0x0005, 0x0480,
    0x0103, 0x0100, 0x0000, 0xff00, 0xff00, 0xff00, 0xff00, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0x0002, 0x0401, 0x0101, 0x0101, 0x0101, 0x0000, 0x0101, 0x0100, 0x0005, 0x0480, 0x0103, 0x0100, 0x0000,
    0xff00, 0xff00, 0xff00, 0xff00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  if (machine.GetGame().name != "lamachin") return;
  C93C46 &settings = machine.SettingsEEPROM();
  const UINT16 *now = settings.Contents();
  const bool written = now[0] == calibrated[0] && now[1] == calibrated[1] && now[2] == calibrated[2];
  if (written && now[19] && now[20] && now[21] && now[22]) return;
  settings.SetContents(calibrated, 64);
  printf("guns calibrated\n");
}

// Where to put a gun so that the game's sight is at x, y of its screen (-1 to 1, right and up positive), for each
// player: as measured with the game's default settings, from the place of the sight
struct GunRange
{
  float middleX[2] = {127.5f, 127.5f}, perX = 127.5f, middleY = 127.5f, perY = 127.5f;
  explicit GunRange(const std::string &game)
  {
    if (game == "gunblade") { middleX[0] = 121.8f; middleX[1] = 136; perX = 110.3f; middleY = 129.1f; perY = -108.7f; }
  }
  static int Value(float v) { return (int) std::lround(std::clamp(v, 0.0f, 255.0f)); }
  int X(int player, float x) const { return Value(middleX[player] + x * perX); }
  int Y(float y) const { return Value(middleY + y * perY); }
};

inline void SetDefaults(Util::Config::Node &config, bool recompiler = true, bool threads = true)
{
  config.Set("MultiThreaded", threads); config.Set("GPUMultiThreaded", threads);
  config.Set("IdleSkip", true); config.Set("Recompiler", recompiler); config.Set("PowerPCFrequency", 0u);
  config.Set("HighLevelGeometrizer", true);
  config.Set("EmulateSound", true); config.Set("EmulateDSB", true); config.Set("FlipStereo", false);
  config.Set("SoundVolume", 100); config.Set("MusicVolume", 100); config.Set("Balance", 0.0f);
  config.Set("BalanceLeftRight", 0.0f); config.Set("BalanceFrontRear", 0.0f); config.Set("NbSoundChannels", 4);
  config.Set("LegacySoundDSP", false); config.Set("ForceFeedback", false); config.Set("NoWhiteFlash", false);
  config.Set("Network", false); config.Set("SimulateNet", true); config.Set("PortIn", 1970u); config.Set("PortOut", 1971u);
  config.Set<std::string>("AddressOut", "127.0.0.1"); config.Set("NetFrameSync", true);
  config.Set("RefreshRate", 0.0f);    // the machine's own; without it the sound board makes sound for 60 frames a second
  config.Set("New3DEngine", true); config.Set("QuadRendering", true); config.Set("WideScreen", false); config.Set("WideBackground", false);
  config.Set("SceneOnly", true);
}

struct NoInput : CInputSystem
{
  NoInput() : CInputSystem("None") {}
  bool InitializeSystem() override { return true; }
  int GetKeyIndex(const char *) override { return -1; }
  const char *GetKeyName(int) override { return ""; }
  bool IsKeyPressed(int, int) const override { return false; }
  int GetMouseAxisValue(int, int) const override { return 0; }
  int GetMouseWheelDir(int) const override { return 0; }
  bool IsMouseButPressed(int, int) const override { return false; }
  int GetJoyAxisValue(int, int) const override { return 0; }
  bool IsJoyPOVInDir(int, int, int) const override { return false; }
  bool IsJoyButPressed(int, int) const override { return false; }
  bool ProcessForceFeedbackCmd(int, int, ForceFeedbackCmd) override { return false; }
  int GetNumKeyboards() const override { return 0; }
  int GetNumMice() const override { return 0; }
  int GetNumJoysticks() const override { return 0; }
  const KeyDetails *GetKeyDetails(int) override { return nullptr; }
  const MouseDetails *GetMouseDetails(int) override { return nullptr; }
  const JoyDetails *GetJoyDetails(int) override { return nullptr; }
  bool Poll() override { return true; }
  void SetMouseVisibility(bool) override {}
};
