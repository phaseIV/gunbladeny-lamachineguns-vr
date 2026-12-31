// Runs random PowerPC programs through the interpreter and the recompiler and compares all state.
#include "CPU/PowerPC/ppc.cpp"
#include <vector>
#include <map>
#include <random>
static const UINT32 RAMSZ = 0x800000;
static std::vector<UINT32> mem(RAMSZ / 4);
struct TestBus : IBus {
  UINT8 *b = (UINT8 *) mem.data();
  UINT8 Read8(UINT32 a) override { return b[(a & (RAMSZ-1)) ^ 3]; }
  UINT16 Read16(UINT32 a) override { return (UINT16) ((Read8(a) << 8) | Read8(a + 1)); }
  UINT32 Read32(UINT32 a) override { return ((UINT32) Read16(a) << 16) | Read16(a + 2); }
  UINT64 Read64(UINT32 a) override { return ((UINT64) Read32(a) << 32) | Read32(a + 4); }
  void Write8(UINT32 a, UINT8 d) override { b[(a & (RAMSZ-1)) ^ 3] = d; }
  void Write16(UINT32 a, UINT16 d) override { Write8(a, d >> 8); Write8(a + 1, (UINT8) d); }
  void Write32(UINT32 a, UINT32 d) override { Write16(a, d >> 16); Write16(a + 2, (UINT16) d); }
  void Write64(UINT32 a, UINT64 d) override { Write32(a, d >> 32); Write32(a + 4, (UINT32) d); }
} bus;
static std::mt19937 rng;
static UINT32 R(UINT32 n) { return rng() % n; }
static UINT32 D(int p, UINT32 t, UINT32 a, UINT32 i) { return (UINT32) p << 26 | t << 21 | a << 16 | (i & 0xFFFF); }
static UINT32 X(int p, UINT32 t, UINT32 a, UINT32 b, UINT32 xo, UINT32 rc) { return (UINT32) p << 26 | t << 21 | a << 16 | b << 11 | xo << 1 | rc; }
// r1 is the data pointer and r2 the index: never written
static UINT32 G() { return 3 + R(29); }
static UINT32 RandomOp()
{
  static const int alu[] = {266,10,138,234,202,40,8,136,232,200,104,235,11,75,491,459,522,778,650,714,746,552,520,648,744,712,616,747,1003,971};
  static const int logic[] = {28,60,444,412,316,284,476,124,24,536,792,954,922,26};
  static const int fp63[] = {21,20,18,25,12,72,40,264,136,14,15,0,32,28,29,30,31,23,26};
  static const int fp59[] = {21,20,18,25,24,28,29,30,31};
  static const int imm[] = {7,8,12,13,14,15}, limm[] = {24,25,26,27,28,29};
  static const int ld[] = {32,34,40,42,36,38,44,48,50,52,54}, ldx[] = {23,87,279,343,151,215,407,535,599,663,727,534,790,662,918};
  static const int upd[] = {33,35,41,43,37,39,45}, crop[] = {33,129,193,225,257,289,417,449};
  switch (R(16)) {
  case 0: case 1: return D(imm[R(6)], G(), G(), rng());
  case 2: return D(limm[R(6)], G(), G(), rng());
  case 3: case 4: return X(31, G(), G(), G(), alu[R(30)], R(2));
  case 5: return X(31, G(), G(), G(), logic[R(14)], R(2));
  case 6: { static const int p[] = {20,21,23}; return (UINT32) p[R(3)] << 26 | (rng() & 0x3FFFFF & ~(31u<<16)) | G() << 21 | G() << 16; }
  case 7: return D(10 + R(2), R(8) << 2, G(), rng());
  case 8: return X(31, R(8) << 2, G(), G(), R(2) ? 0 : 32, 0);
  case 9: case 10: { int o = ld[R(11)]; UINT32 a = R(4) ? R(0x3000) & ~3u : R(0x3000); return D(o, o >= 48 ? R(32) : G(), 1, o >= 48 ? a & ~7u : a); }
  case 11: { int o = ldx[R(15)]; bool f = o >= 535 && o != 662 && o != 790 && o != 918 && o != 534; return X(31, f ? R(32) : G(), 1, 2, o, 0); }
  case 12: { int o = fp63[R(19)]; UINT32 rc = 0;
    if (o == 0 || o == 32) return X(63, R(8) << 2, R(32), R(32), o, 0);
    if (o == 21 || o == 20 || o == 18 || o == 12 || o == 14 || o == 15 || o == 26 || o == 72 || o == 40 || o == 264 || o == 136)
      return X(63, R(32), (o == 21 || o == 20 || o == 18) ? R(32) : 0, R(32), o, rc);
    if (o == 25) return 63u << 26 | R(32) << 21 | R(32) << 16 | R(32) << 6 | 25 << 1;
    return 63u << 26 | R(32) << 21 | R(32) << 16 | R(32) << 11 | R(32) << 6 | o << 1; }
  case 13: { int o = fp59[R(9)]; UINT32 a = R(32), b = R(32), c = R(32); if (o == 24) a = c = 0; else if (o == 25) b = 0; else if (o < 25) c = 0;
    return 59u << 26 | R(32) << 21 | a << 16 | b << 11 | c << 6 | o << 1; }
  case 14: switch (R(5)) {
    case 0: return X(31, G(), 0, 0, 19, 0);                         // mfcr
    case 1: return 31u << 26 | G() << 21 | R(256) << 12 | 144 << 1; // mtcrf
    case 2: return X(31, G(), 1, 0, R(2) ? 339 : 467, 0);           // mfxer/mtxer
    case 3: return X(19, R(32), R(32), R(32), crop[R(8)], 0);
    default: return X(19, R(8) << 2, R(8) << 2, 0, 0, 0); }         // mcrf
  default: switch (R(4)) {
    case 0: return X(31, G(), 1, 2, 20, 0);                         // lwarx
    case 1: return X(31, G(), 1, 2, 150, 1);                        // stwcx.
    case 2: return D(46 + R(2), 20 + R(12), 1, R(0x2000) & ~3u);    // lmw, stmw
    default: return D(upd[R(7)], G(), 1, R(16) * 4); }              // with update of r1
  }
}
struct Snap { PPC_REGS s; std::vector<UINT32> m; };
static const UINT32 CODE = 0x10000, DATA = 0x400000;
static void Run(bool jit, int cycles) { jitEnabled = jit; JitArm64::get().flush(); ppc_execute(cycles); }
static std::string Diff(const PPC_REGS &a, const PPC_REGS &b)
{
  char t[200]; std::string o;
#define F(f) if (memcmp(&a.f, &b.f, sizeof(a.f))) { snprintf(t, sizeof t, " " #f " %llX/%llX", (unsigned long long) a.f, (unsigned long long) b.f); o += t; }
  for (int i = 0; i < 32; i++) F(r[i]) for (int i = 0; i < 8; i++) F(cr[i])
  for (int i = 0; i < 32; i++) if (memcmp(&a.fpr[i], &b.fpr[i], 8)) { snprintf(t, sizeof t, " f[%d] %016llX/%016llX", i, (unsigned long long) a.fpr[i].id, (unsigned long long) b.fpr[i].id); o += t; }
  F(npc) F(lr) F(ctr) F(xer) F(msr) F(fpscr) F(srr0) F(srr1) F(dec) F(total_cycles) F(overrun) F(interrupt_pending)
  return o;
}
static UINT64 RandomFP() {
  FPR f; switch (R(6)) { case 0: return 0; case 1: f.fd = -(double) R(1000); return f.id; case 2: f.fd = (float) (R(100000) / 977.0); return f.id;
  case 3: f.fd = (float) (1.0 / (1 + R(100000))); return f.id; case 4: f.fd = R(1u << 31) * 12345.678; return f.id; default: f.fd = (float) (((int) rng()) / 65536.0); return f.id; } }
int main(int argc, char **argv)
{
  PPC_CONFIG cfg = {}; cfg.pvr = PPC_MODEL_603R; cfg.bus_frequency = BUS_FREQUENCY_66MHZ; cfg.bus_frequency_multiplier = 0x25;
  ppc_init(&cfg); ppc_attach_bus(&bus); ppc_set_recompiler(bus.b);
  static PPC_FETCH_REGION fr[2] = {{0, RAMSZ - 1, mem.data()}, {0, 0, NULL}};
  ppc_set_fetch(fr); ppc_set_timer_ratio(4);
  const int single = argc > 1 ? atoi(argv[1]) : 200000, progs = argc > 2 ? atoi(argv[2]) : 60000;
  std::map<UINT32, int> bad; std::map<UINT32, std::string> ex; int fails = 0, halted = 0, interrupts = 0;
  auto start = [&]() { ppc_reset(); ppc.fatalError = false; ppc.interrupt_pending = 0; for (int i = 0; i < 32; i++) { ppc.r[i] = R(4) ? rng() : (R(2) ? R(64) : 0u - R(64)); ppc.fpr[i].id = RandomFP(); }
    ppc.r[1] = DATA; ppc.r[2] = R(0x2000) & ~7u; for (int i = 0; i < 8; i++) ppc.cr[i] = 1u << (1 + R(3)); ppc.xer = R(2) << 29; ppc.npc = CODE; ppc.ctr = R(8); ppc.fpscr = 0; ppc.dec = 0x7FFFFFFF;
    for (UINT32 i = 0; i < 0x4000; i += 4) { FPR32 v; v.f = (float) ((int) rng() / 1e6); mem[(DATA + i) / 4] = R(2) ? rng() : v.i; } };
  auto compare = [&](int cycles, const char *what) -> std::string {
    // The recompiler finishes its last block, so it goes first and the interpreter runs exactly as many cycles
    PPC_REGS s0 = ppc; std::vector<UINT32> c0(mem.begin() + CODE / 4, mem.begin() + CODE / 4 + 0x400), d0(mem.begin() + DATA / 4 - 0x1000, mem.begin() + DATA / 4 + 0x2000);
    idleLoopPC = 0; idleLoopPasses = 0; Run(true, cycles); PPC_REGS a = ppc;
    std::vector<UINT32> ma(mem.begin() + DATA / 4 - 0x1000, mem.begin() + DATA / 4 + 0x2000);
    std::copy(c0.begin(), c0.end(), mem.begin() + CODE / 4); std::copy(d0.begin(), d0.end(), mem.begin() + DATA / 4 - 0x1000);
    ppc = s0; idleLoopPC = 0; idleLoopPasses = 0; Run(false, (int) a.total_cycles);
    if (ppc.fatalError || ppc.total_cycles == 0) halted++;
    if (ppc.r[0] == 0x7FFF0000) interrupts++;
    a.overrun = ppc.overrun; a.srr0 = ppc.srr0; a.srr1 = ppc.srr1;     // interrupts are taken between blocks
    if (ppc.r[0] == 0x7FFF0000) a.dec = ppc.dec;                       // (so the timer is reloaded a little later)
    std::string d = Diff(ppc, a);
    if (!std::equal(ma.begin(), ma.end(), mem.begin() + DATA / 4 - 0x1000)) d += " RAM"; return d; };
  for (int n = 0; n < single; n++) {                        // one instruction at a time
    rng.seed(n); start(); UINT32 op = RandomOp(); if (!op) continue;
    mem[CODE / 4] = op; mem[CODE / 4 + 1] = 0x48000000;     // b .
    std::string d = compare(2, "single");
    if (!d.empty()) { ++fails; UINT32 p = op >> 26, k = p << 12 | (p == 31 || p == 63 || p == 19 ? (op >> 1) & (p == 63 && ((op >> 1) & 16) ? 31 : 1023) : p == 59 ? (op >> 1) & 31 : 0);
      if (!bad[k]++) { char t[60]; snprintf(t, sizeof t, "%08X:", op); ex[k] = t + d; } } }
  printf("single instructions: %d run, %d differ\n", single, fails);
  for (auto &k : bad) printf("  op %u/%u: %d times, e.g. %s\n", k.first >> 12, k.first & 0xFFF, k.second, ex[k.first].substr(0, 230).c_str());
  int pf = 0;                                               // loops with branches, interrupts by decrementer
  for (int n = 0; n < progs; n++) {
    rng.seed(1000000 + n); start(); int len = 4 + R(40);
    for (int i = 0; i < len; i++) { UINT32 op = RandomOp(); if (!op) op = 0x60000000;
      if (!R(7) && i < len - 3) { UINT32 t = 1 + R(3); op = 16u << 26 | (R(2) ? 12u : 4u) << 21 | R(32) << 16 | (t * 4); }
      mem[CODE / 4 + i] = op; }
    mem[CODE / 4 + len] = 16u << 26 | 16u << 21 | (UINT32) (-(len * 4) & 0xFFFC); mem[CODE / 4 + len + 1] = 0x48000000;
    if (R(2)) {                                             // a timer interrupt on the way: lis r0,0x7FFF / mtdec r0 / rfi
      ppc.msr = MSR_EE; ppc.dec = R(40); ppc.r[0] = 0; mem[0x900 / 4] = 0x3C007FFF; mem[0x904 / 4] = 0x7C1603A6; mem[0x908 / 4] = 0x4C000064; }
    int steps = len;                                        // same number of instructions: single slices of 1 cycle vs whole
    std::string d = compare(steps * 6 + 400, "program");
    if (!d.empty() && pf++ < 8) printf("program %d (%d ops):%s\n", n, len, d.substr(0, 260).c_str());
  }
  printf("programs: %d run, %d differ\n", progs, pf);
  const JitArm64::Stats &st = JitArm64::get().get_stats();
  printf("recompiled blocks: %llu compiled, %llu run, %llu failed\n", (unsigned long long) st.blocks_compiled, (unsigned long long) st.block_executions, (unsigned long long) st.compile_failures);
  printf("programs with a timer interrupt: %d\n", interrupts);
  printf("halted or did nothing: %d\n", halted);
  return fails || pf || halted || st.blocks_compiled < (unsigned) single / 2;
}
