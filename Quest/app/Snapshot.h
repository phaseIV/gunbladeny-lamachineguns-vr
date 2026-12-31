#pragma once
// The machine as it was just after its ROM test, so that only the first start has to go through that test. The file
// holds the memory of the machine: it is made on the headset itself and stays there.
//
// The machine has read its settings and bookkeeping (coins, play time) before the ROM test, so a snapshot holds old
// ones, also in the game's own memory. The bookkeeping is replaced there. If anything else in the battery memory or
// the settings changed, the snapshot isn't used: the machine starts normally and a new one is made.
#include "BlockFile.h"
#include "Model3/Model3.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace Snapshot
{
  static constexpr UINT32 BatteryMemory = 0xF00C0000, BatterySize = 0x20000;
  // L.A. Machineguns' bookkeeping: 50 numbers. In the battery memory twice, 16 bits in every 32; the checksum before it
  static constexpr UINT32 Checksum = 0xC, First = 0x18, Second = 0x1A8, End = 0x338, Numbers = 50, Clock = 9, Credits = 19;
  // In the game's own memory: a copy of them, the clock that runs, the credits (highest byte) and totals from numbers
  // 1 + 2 and 6
  static constexpr UINT32 Copy = 0x1574, Running = 0x4FC, CreditsLeft = 0x12D4, Totals = 0x762E28;

  // The frame after the ROM test, just before the SEGA logo; 0: no snapshots for this game
  inline unsigned Frame(const std::string &game) { return game == "lamachin" ? 1630 : 0; }

  struct Settings
  {
    std::vector<UINT32> battery = std::vector<UINT32>(BatterySize / 4);
    UINT16 eeprom[64];

    Settings() = default;
    explicit Settings(CModel3 &m)
    {
      for (UINT32 i = 0; i < BatterySize; i += 4) battery[i / 4] = m.Read32(BatteryMemory + i);
      memcpy(eeprom, m.SettingsEEPROM().Contents(), sizeof eeprom);
    }

    UINT32 Number(unsigned i) const
    {
      const UINT8 *b = (const UINT8 *) battery.data() + First + i * 8;
      return (UINT32) b[2] << 24 | b[3] << 16 | b[6] << 8 | b[7];
    }

    // Both copies of the bookkeeping are the same
    bool Whole() const { return !memcmp(&battery[First / 4], &battery[Second / 4], Second - First); }

    bool SameButBookkeeping(const Settings &o) const
    {
      for (UINT32 i = 0; i < BatterySize; i += 4) if (i != Checksum && (i < First || i >= End) && battery[i / 4] != o.battery[i / 4]) return false;
      return !memcmp(eeprom, o.eeprom, sizeof eeprom);
    }
  };

  // The bookkeeping in the game's own memory is where it should be
  inline bool Known(CModel3 &m, const Settings &now)
  {
    for (unsigned i = 0; i < Numbers; i++) if (i != Clock && m.Read32(Copy + i * 4) != now.Number(i)) return false;
    return m.Read32(Running) - m.Read32(Copy + Clock * 4) < 1000 && m.Read32(CreditsLeft) >> 24 == now.Number(Credits) >> 24 &&
      m.Read32(Totals) == now.Number(1) + now.Number(2) && m.Read32(Totals + 4) == now.Number(6);
  }

  inline void Renew(CModel3 &m, const Settings &now)
  {
    m.Write32(Running, m.Read32(Running) - m.Read32(Copy + Clock * 4) + now.Number(Clock));
    for (unsigned i = 0; i < Numbers; i++) m.Write32(Copy + i * 4, now.Number(i));
    m.Write32(CreditsLeft, (m.Read32(CreditsLeft) & 0xFFFFFF) | (now.Number(Credits) & 0xFF000000));
    m.Write32(Totals, now.Number(1) + now.Number(2));
    m.Write32(Totals + 4, now.Number(6));
  }

  // After Frame() frames in which nothing was pressed. id: whatever has to be the same to use it again
  inline bool Save(CModel3 &machine, const std::string &file, const std::string &id)
  {
    const Settings now(machine);
    if (!now.Whole() || !Known(machine, now)) return false;
    const std::string part = file + ".new";
    CBlockFile f;
    if (f.Create(part, "Snapshot " + id, "Supermodel Quest") != Result::OKAY) return false;
    f.Write(now.battery.data(), BatterySize);
    f.Write(now.eeprom, sizeof now.eeprom);
    machine.SaveState(&f);
    f.NewBlock("Snapshot end", "");
    f.Close();
    // Only a complete one gets the name
    const bool complete = f.Load(part) == Result::OKAY && f.FindBlock("Snapshot end") == Result::OKAY;
    f.Close();
    if (complete && rename(part.c_str(), file.c_str()) == 0) return true;
    remove(part.c_str());
    return false;
  }

  // After loading the settings and Reset(). False: nothing changed, start normally
  inline bool Load(CModel3 &machine, const std::string &file, const std::string &id)
  {
    CBlockFile f;
    if (f.Load(file) != Result::OKAY) return false;
    const Settings now(machine);
    Settings then;
    bool good = now.Whole() && f.FindBlock("Snapshot end") == Result::OKAY && f.FindBlock("Snapshot " + id) == Result::OKAY &&
      f.Read(then.battery.data(), BatterySize) == BatterySize && f.Read(then.eeprom, sizeof then.eeprom) == sizeof then.eeprom &&
      now.SameButBookkeeping(then);
    if (good)
    {
      machine.LoadState(&f);
      for (UINT32 i = 0; i < BatterySize; i += 4) machine.Write32(BatteryMemory + i, now.battery[i / 4]);
      Renew(machine, now);
    }
    f.Close();
    return good;
  }
}
