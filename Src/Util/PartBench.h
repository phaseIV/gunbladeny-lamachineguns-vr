#pragma once
// Speed log for the Quest port: with SUPERMODEL_BENCH set, prints the CPU time
// (not wall time) that each emulated part uses per frame, average and worst.
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <algorithm>

struct PartBench
{
  const char *name;
  double sum = 0, worst = 0;
  unsigned n = 0, total = 0;
  explicit PartBench(const char *partName) : name(partName) {}
  static bool Enabled() { static const bool on = getenv("SUPERMODEL_BENCH") != nullptr; return on; }
  static double Now()
  {
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
  }
  void Add(double ms)
  {
    sum += ms; worst = std::max(worst, ms); ++n; ++total;
    if (n == 300)
    {
      fprintf(stderr, "PART %-8s to frame %5u  avg %6.2f ms  worst %6.2f ms\n", name, total, sum / n, worst);
      sum = worst = 0; n = 0;
    }
  }
};

struct PartTimer
{
  PartBench &bench;
  double start;
  explicit PartTimer(PartBench &b) : bench(b), start(PartBench::Enabled() ? PartBench::Now() : 0) {}
  ~PartTimer() { if (PartBench::Enabled()) bench.Add(PartBench::Now() - start); }
};
#define PART_TIMER(label) static PartBench partBench_(label); PartTimer partTimer_(partBench_)
