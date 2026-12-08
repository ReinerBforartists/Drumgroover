// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once
// Fast model of the TR-808 / Yocto toms and congas (LT/MT/HT sheet, Tom or Conga switch position): one hit for any tuning, level and accent, synthesised sample by sample.
//
// The model is derived from the LT/MT/HT sheet of the NGSpice circuit:
//  - the linearised network is split once per circuit into the unknowns with and without capacitance (Ue' E Ve = diag(S, 0)); A(tuning) = A0 + A1/t + A2/(1-t) is exact (the tuning
//    pot is a two-resistor stamp), the level pot is one conductance stamp; per knob state the unknowns without capacitance are eliminated exactly and the rest is decomposed
//    (EigReal.h) into modes;
//  - solved per step with Newton: the two Ge diodes of the output stage and the third op-amp of the sheet (input stage and clamp diodes), open loop in the trigger stage and as the
//    remainder on top of its small-signal gain in the ring stage (left out there while the op-amp is linear). In the trigger stage the drive and these currents are linear over a step;
//  - the trigger stage: its injection (the residual of the other nonlinear
//    devices in the first 2.5 ms, independent of tuning and level) is stored per accent at a 6.144 MHz non-uniform raster, the residual of the rest state (Q52 pulse etc.) at 6 kHz,
//    both as piecewise-linear knots (808TomTables.h, generated). The accent is interpolated linearly between the table nodes.
// The ring is stepped at 48 kHz (the rate the tables are made for); the voice resamples to the host rate.
//
// Setup(circuit, tuning, level) costs a few 100 us (once per knob change), Start(accent) about 0.4 ms (trigger stage), Step() one 48 kHz sample.

#include "808TomTables.h"
#include "808TomAccentTables.h"
#include "808TomRetrigTables.h"
#include "808TomRestTables.h"
#include "EigReal.h"
#include "909PcmHatAvx2.h"   // LanesAvailable909(): AVX2 supported by CPU and OS
#if defined(_MSC_VER) && !defined(__clang__) && defined(_M_X64) && !defined(DGG_NO_LANES)
#define TOMFAST_AVX2 1
#include <immintrin.h>
#endif
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define TOMFAST_SSE2 1
#endif
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <mutex>
#include <vector>

namespace dgg {
namespace tomfast {


class TomFast808
{
public:
  static constexpr double kFs = 48000.0, kFineFs = 6144000.0;
  bool lazyRing = false;   // plugin voice: expand the ring-stage table rows while they are read (see FetchAudio); default off (tools expect the complete tables right after Start)

  // circuit = sheet * 2 + (conga ? 1 : 0). Returns false if the model cannot be built.
  bool Setup(int circuit, double tuning, double level)
  {
    circuit = std::clamp(circuit, 0, 5); tuning = std::clamp(tuning, 0.0, 1.0); level = std::clamp(level, 0.0, 1.0);
    if (mReady && circuit == mCircuit && tuning == mTuning && level == mLevel) return true;
    mReady = false; mCircuit = circuit; mTuning = tuning; mLevel = level; mM = &tab::kModels[circuit];
    if (mM->np != 2) return false;
    // the modal model depends on circuit, tuning and level only: a voice that gets settings another voice has solved takes a copy (BuildModes costs a third of a 64-sample block)
    static thread_local std::vector<TomFast808> built; static thread_local size_t next = 0;
    for (const TomFast808& m : built) if (m.mCircuit == circuit && m.mTuning == tuning && m.mLevel == level) { const bool lazy = lazyRing, noRest = mNoRest; *this = m; lazyRing = lazy; mNoRest = noRest; return true; }
    if (!BuildModes(tuning, level)) return false;
    mReady = true;
    if (built.size() < 8) built.push_back(*this); else { built[next] = *this; next = (next + 1) % 8; }
    return true;
  }

  // Starts a hit from the rest state. False: silent (accent below the first node).
  bool Start(double accentVolt)
  {
    mActive = false;
    if (!mReady || !(accentVolt >= tab::kAccent[0])) return false;
    const ModelData& M = *mM;
    int ia = 0; double wa = 0.0;
    if (accentVolt >= tab::kAccent[tab::kNumAccent - 1]) ia = tab::kNumAccent - 1;
    else { int j = 1; while (accentVolt > tab::kAccent[j]) ++j; ia = j - 1; wa = (accentVolt - tab::kAccent[j - 1]) / (tab::kAccent[j] - tab::kAccent[j - 1]); }
    BeginFine(M.fineOff, M.fineRow, M.fineVal, M.nAct, M.nFine, ia, wa, tab::kNumAccent);
    const bool lazy = lazyRing && BeginLazyRing(M.audOff, M.audRow, M.audVal, M.nActA, M.nAud, ia, wa, tab::kNumAccent);
    if (!lazy)
    {
    ExpandTable(M.audOff, M.audRow, M.audVal, M.nActA, M.nAud, nullptr, ia, wa, mAudTab);
    if (tab::kModelsX[mCircuit].nActA != M.nActA)   // the rest-residual set has extra columns (only excited above 4.09 V): zero here
    {
      const int nx = tab::kModelsX[mCircuit].nActA; Vec wide((size_t)M.nAud * nx, 0.0);
      for (int r = 0; r < M.nAud; ++r) for (int c = 0; c < M.nActA; ++c) wide[(size_t)r * nx + c] = mAudTab[(size_t)r * M.nActA + c];
      mAudTab.swap(wide);
    }
    WidenToRing();
    }
    mNumResSets = 0; mDefer = lazy;
    if (mKeep) AddRetrigResidual(accentVolt); else AddRestResidual(accentVolt);
    mDefer = false;
    StartTriggerStage();
    // ring stage state
    mS = 0; mSA = 0; mSB = 0; FetchAudio(0, mDA); mDB = mDA; mActive = true;
    mPreIdx = 0;                                   // sample 0 is the rest level, samples 1..nPre the trigger stage, then the ring
    return true;
  }

  // Starts a hit at an accent 0..1 of the 808 trigger range: 0 = the full MIDI-velocity accent (4.09 V, exactly Start(4.09)), 1 = 14 V (accent voltage 4.09 + accent * 9.91 V). Above 4.09 V the
  // trigger-stage and rest residuals come from the nodes of 808TomAccentTables.h (node 0 = the last node of 808TomTables.h), blended linearly in the accent voltage like the velocity nodes.
  bool StartAccent(double accent01)
  {
    if (!(accent01 > 0.0)) return Start(tab::kAccent[tab::kNumAccent - 1]);
    mActive = false;
    if (!mReady) return false;
    accent01 = std::fmin(accent01, 1.0);
    const ModelData& M = *mM; const tab::ModelDataX& X = tab::kModelsX[mCircuit];
    const double u = accent01 * (tab::kNumAccentX - 1); int ia = (int)u; if (ia >= tab::kNumAccentX - 1) ia = tab::kNumAccentX - 2; const double wa = u - ia;
    BeginFine(X.fineOff, X.fineRow, X.fineVal, M.nAct, M.nFine, ia, wa, tab::kNumAccentX);
    const bool lazy = lazyRing && BeginLazyRing(X.audOff, X.audRow, X.audVal, X.nActA, M.nAud, ia, wa, tab::kNumAccentX);
    if (!lazy)
    {
    ExpandTable(X.audOff, X.audRow, X.audVal, X.nActA, M.nAud, nullptr, ia, wa, mAudTab, tab::kNumAccentX);
    WidenToRing();
    }
    mNumResSets = 0; mDefer = lazy;
    if (mKeep) AddRetrigResidual(4.09 + accent01 * (14.0 - 4.09)); else AddRestResidual(4.09 + accent01 * (14.0 - 4.09));
    mDefer = false;
    StartTriggerStage();
    mS = 0; mSA = 0; mSB = 0; FetchAudio(0, mDA); mDB = mDA; mActive = true;
    mPreIdx = 0;
    return true;
  }

  // next output sample in volts relative to the rest level
  double Step()
  {
    if (!mActive) return 0.0;
    const int nPre = (int)mPreOut.size();
    if (mPreIdx <= nPre)
    {
      const int j = mPreIdx++;
      if (j > 0) RunTriggerStage(j);   // up to this sample; the last one completes the stage
      return mLast = j == 0 ? mAtTrigger : mPreOut[j - 1];
    }
    ++mS;
    if (mS > mSB) { mDA = mDB; mSA = mSB; mSB = mSA + tab::kDecA; FetchAudio(mSB, mDB); }
    const double fr = double(mS - mSA) / double(mSB - mSA);
    LerpDrv(mDA, mDB, fr, mDCur);
    CoreStep(mAud, 0, mDCur);
    return mLast = OutputOf(mAud, mDCur);
  }

  bool Active() const { return mActive; }

  // A further hit on the running circuit (same Setup): the modes and the diode currents keep their state and the trigger stage runs on top of them. The device
  // residual is the one of a second hit gapSec after the last (808TomRetrigTables.h: the capacitors of the trigger branch are still charged). False: nothing to continue.
  static constexpr double kRetrigMaxGap = 2.5;
  // the ring stage (slow modes), or the trigger stage of the last hit still running (a flam: all modes)
  bool CanRetrigger() const { return mReady && mAud.K > 0 && (InRing() || (mPreIdx > 1 && (int)mEta.size() == mFine.K)); }
  bool InRing() const { return (int)mEta.size() == mAud.K && mPreIdx > (int)mPreOut.size(); }
  bool Retrigger(double accent01, double gapSec)
  {
    if (!CanRetrigger() || !(gapSec < kRetrigMaxGap)) return false;
    mGap = gapSec; mAtTrigger = mActive ? Step() : 0.0;   // the sample of the trigger itself is the ring one step further, not yet touched by the new hit
    if (!InRing())
    {   // the trigger stage of the last hit is still running: the slow modes go on from the present instant
      ToRing(); mPreIdx = (int)mPreOut.size() + 1;
    }
    mKeep = true;
    const bool ok = StartAccent(accent01);
    mKeep = false; return ok;
  }

  // The circuit goes on while no samples are asked for: n ring-stage samples of free decay of the modes (no drive, diodes idle). One power per mode.
  void Coast(long n)
  {
    if (!CanRetrigger() || !InRing() || n <= 0) return;
    for (int q = 0; q < mAud.K; ++q)
    {
      const cplx d(mAud.ED[(size_t)q].re, mAud.ED[(size_t)q].im), x = cplx(mEta[q].re, mEta[q].im) * std::pow(d, (double)n);
      mEta[q] = {x.real(), x.imag()};
    }
    for (int p = 0; p < kNp; ++p) mG[p] = mGOld[p] = 0.0;
  }

private:
  using ModelData = tab::ModelData;
  using cplx = std::complex<double>;
  using Vec = std::vector<double>;
  struct Cx { double re = 0.0, im = 0.0; };
  static constexpr int kNp = 3;   // the two diode junctions and the input stage of the third op-amp of the sheet
  struct Drv { std::vector<Cx> br; std::vector<double> rr; double cr[kNp] = {}; double cn = 0.0; double yr = 0.0; };
  // diode: current a -> b, controlled by v(a) - v(b) (b < 0: the voltage vb).  op-amp: current leaving node a (its internal node), controlled by wa v(ca) + wb v(cb) - offset;
  // IS = slew current limit, vte = IS / gm, bv = transconductance at rest (the linear part of the network already holds it)
  struct Port { int a, b; double vb, IS, vte, bv; int hasbv; double v0, i0; int opamp = 0, ca = -1, cb = -1; double wa = 0.0, wb = 0.0; };
  struct ColSet { int n = 0; std::vector<Cx> TK; Vec TC, TY, TN; };   // table columns -> modal drive (K x n), static port voltage (2 x n), static output (n)

  static constexpr double kPi = 3.14159265358979323846, kE = 2.71828182845904523536;
  static constexpr int kMaxExp = tab::kMaxFineExp;
  // One modal decomposition of the reduced network: the trigger stage steps ALL stable modes (its first 100 us excite modes up to MHz, they shape the attack), the ring stage only
  // the modes below 3 kHz (the faster ones are static there and enter through the static correction).
  struct ModeSet
  {
    int K = 0; std::vector<int> keep;
    std::vector<Cx> PH0;   // weight of the old drive (fine stage; PH = weight of the new one)
    std::vector<Cx> Bm, PhiM, OvM, ED, PH;       // Bm: K x 2, PhiM: 2 x K; ED/PH: exact step factors (trigger stage: the 2^e fine steps, ring stage: the 48 kHz step)
    double Psi[kNp * kNp] = {}, Og[kNp] = {}, Jl[(kMaxExp + 1) * kNp * kNp] = {};
    ColSet cs;
    Port op{};   // the op-amp port as this stage sees it
    std::vector<Cx> PhiN; double PsiN[kNp] = {}, Jn[(kMaxExp + 1) * kNp] = {};   // the internal node of that op-amp (controls its clamps)
    std::vector<cplx> Vy, Wy; std::vector<double> fac;   // dynamic coordinates y = Re sum fac Vy eta ; eta = Wy y
    // all modes real (trigger stage): the same quantities as plain arrays, Kp entries (padding zero)
    bool real = false; int Kp = 0;   // Kp: K rounded up to a multiple of 4
    Vec rPH0;
    Vec rBm, rPhi, rOv, rPhiN, rED, rPH, rTK;   // rBm, rPhi: kNp x Kp; rED, rPH: nE x Kp; rTK: columns x Kp
  };

  // ---------------- small dense linear algebra ----------------
  static bool InvertReal(int n, const Vec& A, Vec& Ainv)
  {
    Vec M(A); Ainv.assign((size_t)n * n, 0.0); for (int i = 0; i < n; ++i) Ainv[(size_t)i * n + i] = 1.0;
    for (int c = 0; c < n; ++c)
    {
      int p = c; for (int r = c + 1; r < n; ++r) if (std::fabs(M[(size_t)r * n + c]) > std::fabs(M[(size_t)p * n + c])) p = r;
      if (M[(size_t)p * n + c] == 0.0) return false;
      if (p != c) for (int j = 0; j < n; ++j) { std::swap(M[(size_t)c * n + j], M[(size_t)p * n + j]); std::swap(Ainv[(size_t)c * n + j], Ainv[(size_t)p * n + j]); }
      const double d = 1.0 / M[(size_t)c * n + c]; for (int j = 0; j < n; ++j) { M[(size_t)c * n + j] *= d; Ainv[(size_t)c * n + j] *= d; }
      for (int r = 0; r < n; ++r) if (r != c) { const double f = M[(size_t)r * n + c]; if (f != 0.0) for (int j = 0; j < n; ++j) { M[(size_t)r * n + j] -= f * M[(size_t)c * n + j]; Ainv[(size_t)r * n + j] -= f * Ainv[(size_t)c * n + j]; } }
    }
    return true;
  }
  static void MatMul(int a, int b, int c, const Vec& A, const Vec& B, Vec& C)   // C(a x c) = A(a x b) B(b x c)
  {
    C.assign((size_t)a * c, 0.0);
    for (int i = 0; i < a; ++i) for (int k = 0; k < b; ++k) { const double x = A[(size_t)i * b + k]; if (x == 0.0) continue; for (int j = 0; j < c; ++j) C[(size_t)i * c + j] += x * B[(size_t)k * c + j]; }
  }

  // Ge diode junction (the engine's DiodeEval characteristic)
  static void PortIG(const Port& p, double v, double& i, double& g)
  {
    if (!p.opamp) { DiodeIG(p, v, i, g); return; }
    const double t = std::tanh(v / p.vte); i = -p.IS * t + p.bv * v; g = -p.IS * (1.0 - t * t) / p.vte + p.bv;
  }
  // clamps of the op-amp: internal node -> VCC - headroom and VEE + headroom -> internal node (Is 1e-20, n 1); current leaving the node and its derivative
  static constexpr double kClampV = 15.0 - (15.0 - (14.275 - 0.885)), kClampIs = 1e-20, kClampVt = 0.0258649;
  static void ClampIG(double v, double& i, double& g)
  {
    if (std::fabs(v) < kClampV + 0.2) { i = 0.0; g = 0.0; return; }   // < 3e-17 A
    const double hi = std::exp(std::min((v - kClampV) / kClampVt, 80.0)), lo = std::exp(std::min((-kClampV - v) / kClampVt, 80.0));
    i = kClampIs * (hi - lo); g = kClampIs * (hi + lo) / kClampVt;
  }
  // step of the internal node that the exponential can follow (as pnjlim): beyond the knee only logarithmically
  static double ClampLimit(double v, double dv)
  {
    const double knee = kClampV + 0.85, side = v + dv >= 0.0 ? 1.0 : -1.0, a = side * v, b = side * (v + dv);
    if (b <= knee || b <= a + 2.0 * kClampVt) return 1.0;
    const double t = a > knee ? a + kClampVt * std::log1p((b - a) / kClampVt) : knee;
    return (t - a) / (b - a);
  }
  // the control voltage of a port as a linear combination of node quantities x[node]
  template <class F> static double Control(const Port& p, F x) { return p.opamp ? p.wa * x(p.ca) + p.wb * x(p.cb) : x(p.a) - (p.b >= 0 ? x(p.b) : 0.0); }

  static void DiodeIG(const Port& p, double v, double& i, double& g)
  {
    if (v >= -3.0 * p.vte) { const double e = std::exp(std::min(v / p.vte, 700.0)); i = p.IS * (e - 1.0); g = p.IS * e / p.vte; }
    else if (!p.hasbv || v >= -p.bv) { const double arg = 3.0 * p.vte / (v * kE), a3 = arg * arg * arg; i = -p.IS * (1.0 + a3); g = p.IS * 3.0 * a3 / v; }
    else { const double e = std::exp(-(p.bv + v) / p.vte); i = -p.IS * e; g = p.IS * e / p.vte; }
  }

  // level knob -> conductance of the level pot stamp (piecewise-linear f(level), g = 1/(Rl f))
  double GLevel(double level) const
  {
    const int nk = tab::kNumLevelKnots; const double* k = tab::kLevelKnots; double f = 0.0;
    if (level <= k[0]) f = k[1]; else if (level >= k[(nk - 1) * 2]) f = k[(nk - 1) * 2 + 1];
    else for (int i = 1; i < nk; ++i) if (level <= k[i * 2]) { f = k[(i - 1) * 2 + 1] + (level - k[(i - 1) * 2]) / (k[i * 2] - k[(i - 1) * 2]) * (k[i * 2 + 1] - k[(i - 1) * 2 + 1]); break; }
    return 1.0 / (mM->Rl * std::max(f, 1e-9));
  }

  // ---------------- per circuit: Ue' A0 Ve and the constant diagonal of Ue' E Ve ----------------
  struct Base { std::once_flag once; Vec As0, S; };
  static const Base& BaseOf(int circuit)
  {
    static Base base[6]; Base& b = base[circuit];
    std::call_once(b.once, [&] {
      const ModelData& M = tab::kModels[circuit]; const int N = M.N, m = M.m; const double* Ve = M.V; const double* Ue = M.W;
      b.As0.assign((size_t)N * N, 0.0); b.S.assign((size_t)m, 0.0);
      for (int i = 0; i < M.nA; ++i) Stamp(b.As0, Ve, Ue, N, M.aIdx[i] / N, M.aIdx[i] % N, M.a0[i]);
      for (int e = 0; e < M.nE; ++e) { const int i = M.eIdx[e] / N, j = M.eIdx[e] % N; for (int k = 0; k < m; ++k) b.S[k] += Ue[(size_t)i * N + k] * M.eVal[e] * Ve[(size_t)j * N + k]; }
    });
    return b;
  }
  // As += v * Ue' e_row e_col' Ve
  static void Stamp(Vec& As, const double* Ve, const double* Ue, int N, int row, int col, double v)
  {
    if (v == 0.0) return;
    for (int i = 0; i < N; ++i) { const double u = v * Ue[(size_t)row * N + i]; if (u == 0.0) continue; double* o = &As[(size_t)i * N]; const double* w = &Ve[(size_t)col * N]; for (int j = 0; j < N; ++j) o[j] += u * w[j]; }
  }

  // ---------------- per knob state: modal form ----------------
  bool BuildModes(double tuning, double level)
  {
    const ModelData& M = *mM; const int N = M.N, m = M.m, np = kNp; const double* Ve = M.V; const double* Ue = M.W;
    const Base& base = BaseOf(mCircuit);
    Vec As(base.As0);
    for (int i = 0; i < M.nA; ++i) Stamp(As, Ve, Ue, N, M.aIdx[i] / N, M.aIdx[i] % N, M.a1[i] / std::max(tuning, 0.002) + M.a2[i] / std::max(1.0 - tuning, 0.002));   // both halves of the 500 ohm pot floored at 1 ohm, as in the circuit
    const double dg = GLevel(level) - GLevel(0.5); const int i0 = M.iL0, i1 = M.iL1;
    Stamp(As, Ve, Ue, N, i0, i0, dg); Stamp(As, Ve, Ue, N, i1, i1, dg); Stamp(As, Ve, Ue, N, i0, i1, -dg); Stamp(As, Ve, Ue, N, i1, i0, -dg);
    mPorts.resize(np);
    for (int r = 0; r < 2; ++r)
    {
      const double* p = &M.ports[(size_t)r * 7]; Port& q = mPorts[r]; q.a = (int)p[0]; q.b = (int)p[1]; q.vb = p[2]; q.IS = p[3]; q.vte = p[4]; q.bv = p[5]; q.hasbv = (int)p[6];
      q.v0 = M.rest[q.a] - (q.b >= 0 ? M.rest[q.b] : q.vb); double g; DiodeIG(q, q.v0, q.i0, g); q.opamp = 0;
    }
    {   // uPC4558 input stage of the third op-amp (LT / HT sheet and MT sheet differ by one node): tanh slew limit, offset 0.5 mV, CMRR 31622.8, gm = 2 pi 3 MHz 53 pF, Imax = 1 MHz 53 pF
      const bool mt = mCircuit / 2 == 1; const double gm = 2.0 * 3.14159265 * 3e6 * 53e-12, imax = 1e6 * 53e-12;
      Port& q = mPorts[2]; q.opamp = 1; mRestN = M.rest[mt ? 61 : 60]; q.a = mt ? 61 : 60; q.b = -1; q.ca = mt ? 40 : 38; q.cb = mt ? 9 : 8; q.wa = 1.0 + 0.5 / 31622.8; q.wb = -1.0 + 0.5 / 31622.8;
      q.IS = imax; q.vte = imax / gm; q.hasbv = 0; q.vb = 0.0;
      q.v0 = q.wa * M.rest[q.ca] + q.wb * M.rest[q.cb] - 0.5e-3; const double t = std::tanh(q.v0 / q.vte); (void)t; q.bv = 0.0; double g; PortIG(q, q.v0, q.i0, g);
    }
    for (int pass = 0; pass < 2; ++pass)
    {
    if (pass == 1)
    {
      Port& q = mPorts[2]; const double gm = 2.0 * 3.14159265 * 3e6 * 53e-12, t = std::tanh(q.v0 / q.vte), g = gm * (1.0 - t * t);
      Stamp(As, Ve, Ue, N, q.a, q.ca, -g * q.wa); Stamp(As, Ve, Ue, N, q.a, q.cb, -g * q.wb); q.bv = g; double gd; PortIG(q, q.v0, q.i0, gd);
    }
    // M.V / M.W = Ve / Ue with Ue' E Ve = diag(S, 0), independent of the knobs: the na = N - m unknowns without capacitance are eliminated exactly per knob state.
    // With V = Ve1 - Ve2 X and W' = Ue1' - Y Ue2' (X = A22^-1 A21, Y = A12 A22^-1): W' E V = S, W' A V = A11 - A12 X, A^-1 - V Ar^-1 W' = Ve2 A22^-1 Ue2'.
    const int na = N - m; Vec Ai, X, Y, A12((size_t)m * na);
    {
      Vec A22((size_t)na * na), A21((size_t)na * m);
      for (int i = 0; i < na; ++i) { for (int j = 0; j < na; ++j) A22[(size_t)i * na + j] = As[(size_t)(m + i) * N + m + j]; for (int j = 0; j < m; ++j) A21[(size_t)i * m + j] = As[(size_t)(m + i) * N + j]; }
      for (int i = 0; i < m; ++i) for (int j = 0; j < na; ++j) A12[(size_t)i * na + j] = As[(size_t)i * N + m + j];
      if (!InvertReal(na, A22, Ai)) return false;
      MatMul(na, na, m, Ai, A21, X); MatMul(m, na, na, A12, Ai, Y);
    }
    Vec Aq; MatMul(m, na, m, A12, X, Aq);
    for (int i = 0; i < m; ++i) { const double is = 1.0 / base.S[i]; for (int j = 0; j < m; ++j) Aq[(size_t)i * m + j] = -(As[(size_t)i * N + j] - Aq[(size_t)i * m + j]) * is; }
    Vec wr(m), wi(m), Vr((size_t)m * m);
    if (!eig::EigReal(m, Aq.data(), wr.data(), wi.data(), Vr.data())) return false;
    std::vector<cplx> VrC((size_t)m * m), WrC((size_t)m * m);
    for (int k = 0; k < m; ++k)
      for (int i = 0; i < m; ++i)
      {
        if (wi[k] == 0) VrC[(size_t)i * m + k] = Vr[(size_t)i * m + k];
        else if (wi[k] > 0) VrC[(size_t)i * m + k] = cplx(Vr[(size_t)i * m + k], Vr[(size_t)i * m + k + 1]);
        else VrC[(size_t)i * m + k] = cplx(Vr[(size_t)i * m + k - 1], -Vr[(size_t)i * m + k]);
      }
    {   // left eigenvectors from the inverse of the real eigenvector matrix: a pair has w = (r_k - i r_k+1) / 2 and its conjugate
      Vec Wr; if (!InvertReal(m, Vr, Wr)) return false;
      for (int k = 0; k < m; ++k)
        for (int j = 0; j < m; ++j)
        {
          if (wi[k] == 0) WrC[(size_t)k * m + j] = Wr[(size_t)k * m + j];
          else if (wi[k] > 0) { const cplx w(0.5 * Wr[(size_t)k * m + j], -0.5 * Wr[(size_t)(k + 1) * m + j]); WrC[(size_t)k * m + j] = w; WrC[(size_t)(k + 1) * m + j] = std::conj(w); }
        }
    }
    // rows of V and Rg = A^-1 - V Ar^-1 W' that are read (port nodes, output); columns of W' and Rg that are driven (port nodes, table columns)
    auto rowV = [&](int node, double* v) { for (int j = 0; j < m; ++j) v[j] = Ve[(size_t)node * N + j]; for (int k = 0; k < na; ++k) { const double a = Ve[(size_t)node * N + m + k]; if (a != 0.0) for (int j = 0; j < m; ++j) v[j] -= a * X[(size_t)k * m + j]; } };
    auto colW = [&](int node, double* w) { for (int i = 0; i < m; ++i) { double v = Ue[(size_t)node * N + i]; for (int k = 0; k < na; ++k) v -= Y[(size_t)i * na + k] * Ue[(size_t)node * N + m + k]; w[i] = v; } };
    int nodes[8], nn8 = 0;   // the nodes whose voltages are read
    auto slot = [&](int node) { for (int i = 0; i < nn8; ++i) if (nodes[i] == node) return i; nodes[nn8] = node; return nn8++; };
    for (int r = 0; r < np; ++r) { const Port& p = mPorts[r]; if (p.opamp) { slot(p.ca); slot(p.cb); } else { slot(p.a); if (p.b >= 0) slot(p.b); } }
    slot(M.out); slot(mPorts[2].a);
    Vec Vn((size_t)nn8 * m), G((size_t)nn8 * na, 0.0);   // V rows and Ve2 A22^-1 of those nodes
    for (int s = 0; s < nn8; ++s)
    {
      rowV(nodes[s], &Vn[(size_t)s * m]);
      for (int k = 0; k < na; ++k) { const double a = Ve[(size_t)nodes[s] * N + m + k]; if (a != 0.0) for (int j = 0; j < na; ++j) G[(size_t)s * na + j] += a * Ai[(size_t)k * na + j]; }
    }
    auto rgCol = [&](int node, double* out) { for (int s = 0; s < nn8; ++s) { double v = 0; for (int k = 0; k < na; ++k) v += G[(size_t)s * na + k] * Ue[(size_t)node * N + m + k]; out[s] = v; } };
    Vec Bq((size_t)m * np);
    {
      Vec wa(m), wb(m, 0.0);
      for (int r = 0; r < np; ++r)
      {
        colW(mPorts[r].a, wa.data()); if (mPorts[r].b >= 0) colW(mPorts[r].b, wb.data()); else std::fill(wb.begin(), wb.end(), 0.0);
        for (int j = 0; j < m; ++j) Bq[(size_t)j * np + r] = -(wa[j] - wb[j]) / base.S[j];
      }
    }
    // wmax: modes with |lambda| below it are stepped, the others are static; cols: the residual-table columns this stage is driven by
    auto makeSet = [&](ModeSet& S, double wmax, const int* cols, int nc, bool fine) {
      Vec fac; S.keep.clear();
      for (int k = 0; k < m; ++k)
      {
        const double ab = std::hypot(wr[k], wi[k]);
        if (ab < wmax && wr[k] < 0 && wi[k] >= 0) { S.keep.push_back(k); fac.push_back(wi[k] == 0 ? 1.0 : 2.0); }
      }
      const int K = (int)S.keep.size(); S.K = K; const std::vector<int>& keep = S.keep;
      S.fac = fac; S.Vy.assign((size_t)m * K, cplx(0, 0)); S.Wy.assign((size_t)K * m, cplx(0, 0));
      for (int q = 0; q < K; ++q) for (int i = 0; i < m; ++i) { S.Vy[(size_t)i * K + q] = VrC[(size_t)i * m + keep[q]]; S.Wy[(size_t)q * m + i] = WrC[(size_t)keep[q] * m + i]; }
      // modes of every node row
      std::vector<cplx> Nv((size_t)nn8 * m);
      for (int s = 0; s < nn8; ++s) for (int k = 0; k < m; ++k) { cplx t = 0; for (int j = 0; j < m; ++j) t += Vn[(size_t)s * m + j] * VrC[(size_t)j * m + k]; Nv[(size_t)s * m + k] = t; }
      auto mode = [&](int node, int k) { return Nv[(size_t)slot(node) * m + k]; };
      auto ctl = [&](const Port& p, int k) { return p.opamp ? p.wa * mode(p.ca, k) + p.wb * mode(p.cb, k) : mode(p.a, k) - (p.b >= 0 ? mode(p.b, k) : cplx(0, 0)); };
      const int nn = mPorts[2].a;
      S.Bm.assign((size_t)K * np, Cx{}); S.PhiM.assign((size_t)np * K, Cx{}); S.OvM.assign(K, Cx{}); S.PhiN.assign((size_t)K, Cx{});
      std::vector<cplx> lam(K);
      for (int q = 0; q < K; ++q)
      {
        const int k = keep[q]; lam[q] = cplx(wr[k], wi[k]);
        for (int r = 0; r < np; ++r) { cplx t = 0; for (int j = 0; j < m; ++j) t += WrC[(size_t)k * m + j] * Bq[(size_t)j * np + r]; S.Bm[(size_t)q * np + r] = {t.real(), t.imag()}; }
        for (int r = 0; r < np; ++r) { const cplx t = fac[q] * ctl(mPorts[r], k); S.PhiM[(size_t)r * K + q] = {t.real(), t.imag()}; }
        { const cplx t = fac[q] * mode(M.out, k); S.OvM[q] = {t.real(), t.imag()}; }
        { const cplx t = fac[q] * mode(nn, k); S.PhiN[q] = {t.real(), t.imag()}; }
      }
      // table columns: modal drive, and the column of W' itself
      ColSet& cs = S.cs; cs.n = nc; cs.TK.assign((size_t)K * nc, Cx{}); cs.TC.assign((size_t)np * nc, 0.0); cs.TY.assign(nc, 0.0); cs.TN.assign(nc, 0.0);
      Vec UrMap((size_t)m * nc), w(m);
      for (int c = 0; c < nc; ++c) { colW(cols[c], w.data()); for (int j = 0; j < m; ++j) UrMap[(size_t)j * nc + c] = -w[j] / base.S[j]; }
      for (int q = 0; q < K; ++q) for (int c = 0; c < nc; ++c) { cplx t = 0; for (int j = 0; j < m; ++j) t += WrC[(size_t)keep[q] * m + j] * UrMap[(size_t)j * nc + c]; cs.TK[(size_t)q * nc + c] = {t.real(), t.imag()}; }
      // static part: Xs[node, port] and Xr[node, column] = -(sum over the modes left out of V v w / lambda) - Rg
      Vec Xs((size_t)nn8 * np, 0.0), Xr((size_t)nn8 * nc, 0.0);
      for (int k = 0, q = 0; k < m; ++k)
      {
        if (wi[k] < 0) continue;
        if (q < K && keep[q] == k) { ++q; continue; }
        const double f = wi[k] == 0 ? 1.0 : 2.0; const cplx il = f / cplx(wr[k], wi[k]);
        for (int c = 0; c < np + nc; ++c)
        {
          cplx t = 0; for (int j = 0; j < m; ++j) t += WrC[(size_t)k * m + j] * (c < np ? Bq[(size_t)j * np + c] : UrMap[(size_t)j * nc + c - np]);
          t *= il;
          for (int s = 0; s < nn8; ++s) (c < np ? Xs[(size_t)s * np + c] : Xr[(size_t)s * nc + c - np]) -= (Nv[(size_t)s * m + k] * t).real();
        }
      }
      {
        double a[8], b[8];
        for (int r = 0; r < np; ++r) { rgCol(mPorts[r].a, a); if (mPorts[r].b >= 0) rgCol(mPorts[r].b, b); else for (double& x : b) x = 0.0; for (int s = 0; s < nn8; ++s) Xs[(size_t)s * np + r] -= a[s] - b[s]; }
        for (int c = 0; c < nc; ++c) { rgCol(cols[c], a); for (int s = 0; s < nn8; ++s) Xr[(size_t)s * nc + c] -= a[s]; }
      }
      for (int r = 0; r < np; ++r)
      {
        for (int c = 0; c < np; ++c) S.Psi[r * np + c] = Control(mPorts[r], [&](int i) { return Xs[(size_t)slot(i) * np + c]; });
        S.Og[r] = Xs[(size_t)slot(M.out) * np + r];
      }
      for (int c = 0; c < np; ++c) S.PsiN[c] = Xs[(size_t)slot(nn) * np + c];
      for (int r = 0; r < np; ++r) for (int c = 0; c < nc; ++c) cs.TC[(size_t)r * nc + c] = Control(mPorts[r], [&](int i) { return Xr[(size_t)slot(i) * nc + c]; });
      for (int c = 0; c < nc; ++c) { cs.TY[c] = Xr[(size_t)slot(M.out) * nc + c]; cs.TN[c] = Xr[(size_t)slot(nn) * nc + c]; }
      // exact step factors and the linear port coupling of one step
      const int nE = fine ? kMaxExp + 1 : 1; S.ED.assign((size_t)nE * K, Cx{}); S.PH.assign((size_t)nE * K, Cx{}); S.PH0.assign((size_t)nE * K, Cx{});
      for (int e = 0; e < nE; ++e)
      {
        const double h = fine ? (double)(1 << e) / kFineFs : 1.0 / kFs; Cx* ed = &S.ED[(size_t)e * K]; Cx* ph = &S.PH[(size_t)e * K];
        for (int q = 0; q < K; ++q)
        {
          const cplx edq = std::exp(lam[q] * h), phq = 0.5 * ((std::abs(lam[q]) > 1e-12) ? (edq - 1.0) / lam[q] : cplx(h, 0));
          ed[q] = {edq.real(), edq.imag()}; ph[q] = {phq.real(), phq.imag()}; S.PH0[(size_t)e * K + q] = ph[q];
          if (fine)
          {   // drive linear over the step: h (phi1 - phi2) u0 + h phi2 u1
            const cplx z = lam[q] * h;
            cplx p1, p2;
            if (std::abs(z) < 1e-2) { p1 = 1.0 + z * (0.5 + z * (1.0 / 6 + z / 24.0)); p2 = 0.5 + z * (1.0 / 6 + z * (1.0 / 24 + z / 120.0)); }
            else { p1 = (edq - 1.0) / z; p2 = (p1 - 1.0) / z; }
            const cplx w0 = h * (p1 - p2), w1 = h * p2; S.PH0[(size_t)e * K + q] = {w0.real(), w0.imag()}; ph[q] = {w1.real(), w1.imag()};
          }
        }
        for (int p = 0; p < np; ++p) for (int c = 0; c < np; ++c)
        {
          double dv = S.Psi[p * np + c];
          for (int q = 0; q < K; ++q) dv += CxMulRe(S.PhiM[(size_t)p * K + q], ph[q], S.Bm[(size_t)q * np + c]);
          S.Jl[(e * np + p) * np + c] = dv;
        }
        for (int c = 0; c < np; ++c) { double dv = S.PsiN[c]; for (int q = 0; q < K; ++q) dv += CxMulRe(S.PhiN[q], ph[q], S.Bm[(size_t)q * np + c]); S.Jn[e * np + c] = dv; }
      }
      S.real = false;
#ifdef TOMFAST_SSE2
      if (fine)
      {
        S.real = true; for (int q = 0; q < K; ++q) if (lam[q].imag() != 0.0) S.real = false;
      }
#endif
      if (S.real)
      {
        const int Kp = (K + 3) & ~3; S.Kp = Kp;
        S.rBm.assign((size_t)np * Kp, 0.0); S.rPhi.assign((size_t)np * Kp, 0.0); S.rOv.assign(Kp, 0.0); S.rPhiN.assign(Kp, 0.0); S.rED.assign((size_t)nE * Kp, 0.0); S.rPH.assign((size_t)nE * Kp, 0.0); S.rPH0.assign((size_t)nE * Kp, 0.0); S.rTK.assign((size_t)nc * Kp, 0.0);
        for (int q = 0; q < K; ++q)
        {
          for (int p = 0; p < np; ++p) { S.rBm[(size_t)p * Kp + q] = S.Bm[(size_t)q * np + p].re; S.rPhi[(size_t)p * Kp + q] = S.PhiM[(size_t)p * K + q].re; }
          S.rOv[q] = S.OvM[q].re; S.rPhiN[q] = S.PhiN[q].re;
          for (int e = 0; e < nE; ++e) { S.rED[(size_t)e * Kp + q] = S.ED[(size_t)e * K + q].re; S.rPH[(size_t)e * Kp + q] = S.PH[(size_t)e * K + q].re; S.rPH0[(size_t)e * Kp + q] = S.PH0[(size_t)e * K + q].re; }
          for (int c = 0; c < nc; ++c) S.rTK[(size_t)c * Kp + q] = cs.TK[(size_t)q * nc + c].re;
        }
      }
    };
    if (pass == 0) { makeSet(mFine, 1e30, M.act, M.nAct, true); mFine.op = mPorts[2]; }
    else
    {
    // ring-stage columns: those of the rest residual, then the remaining ones of the trigger stage (a further hit can still drive them after the hand-over; zero for a hit from rest)
    { const tab::ModelDataX& X = tab::kModelsX[mCircuit]; mRing.assign(X.actA, X.actA + X.nActA); for (int i = 0; i < M.nAct; ++i) if (std::find(mRing.begin(), mRing.end(), M.act[i]) == mRing.end()) mRing.push_back(M.act[i]); }
    makeSet(mAud, 2.0 * kPi * 3000.0, mRing.data(), (int)mRing.size(), false);
    mAud.op = mPorts[2];
    }
    }
    BuildHandover(m);
    // time axis of the trigger-stage rows (fine samples at the end of each step)
    mFineT.resize(M.nFine); { double t = 0; for (int s = 0; s < M.nFine; ++s) { t += (double)(1 << M.fExp[s]); mFineT[s] = t; } }
    return true;
  }

  // matrices that carry the modal state of one stage into the other: y = Re sum_f fac Vy eta_f, eta_r = Wy_r y
  void BuildHandover(int m)
  {
    auto make = [m](const ModeSet& from, const ModeSet& to, std::vector<cplx>& G1, std::vector<cplx>& G2)
    {
      G1.assign((size_t)to.K * from.K, cplx(0, 0)); G2 = G1;
      if (from.real)
      {
        for (int p = 0; p < to.K; ++p) for (int i = 0; i < m; ++i) { const cplx w = to.Wy[(size_t)p * m + i]; const double wre = w.real(), wim = w.imag(); cplx* o = &G1[(size_t)p * from.K]; for (int q = 0; q < from.K; ++q) { const double v = 0.5 * from.Vy[(size_t)i * from.K + q].real(); o[q] += cplx(wre * v, wim * v); } }
        G2 = G1; return;
      }
      for (int p = 0; p < to.K; ++p) for (int q = 0; q < from.K; ++q)
      {
        cplx a = 0, b = 0; for (int i = 0; i < m; ++i) { a += to.Wy[(size_t)p * m + i] * from.Vy[(size_t)i * from.K + q]; b += to.Wy[(size_t)p * m + i] * std::conj(from.Vy[(size_t)i * from.K + q]); }
        G1[(size_t)p * from.K + q] = 0.5 * from.fac[q] * a; G2[(size_t)p * from.K + q] = 0.5 * from.fac[q] * b;
      }
    };
    make(mFine, mAud, mF2A1, mF2A2); make(mAud, mFine, mA2F1, mA2F2);
  }
  static void Hand(const std::vector<cplx>& G1, const std::vector<cplx>& G2, const std::vector<Cx>& from, std::vector<Cx>& to, int nTo)
  {
    const int nf = (int)from.size(); to.assign((size_t)nTo, Cx{});
    for (int p = 0; p < nTo; ++p) { cplx t = 0; for (int q = 0; q < nf; ++q) { const cplx e(from[q].re, from[q].im); t += G1[(size_t)p * nf + q] * e + G2[(size_t)p * nf + q] * std::conj(e); } to[p] = {t.real(), t.imag()}; }
  }
  // the op-amp port current changes its meaning with the stage: remainder = full + g_rest (v - v0)
  void ConvertPort(double sign) { const double d = sign * mAud.op.bv * (mVop - mAud.op.v0); mG[2] += d; mGOld[2] = mG[2]; }
  void ToRing() { SyncReal(); Hand(mF2A1, mF2A2, mEta, mSlow, mAud.K); mEta = mSlow; ConvertPort(1.0); }
  void ToTrigger() { Hand(mA2F1, mA2F2, mEta, mSlow, mFine.K); mEta = mSlow; ConvertPort(-1.0); }

  static double CxMulRe(Cx a, Cx b, Cx c) { const double r = a.re * b.re - a.im * b.im, i = a.re * b.im + a.im * b.re; return r * c.re - i * c.im; }

  // knots -> blended full table (rows x ncols): (1-wa) * node ia + wa * node ia+1; time[] = time axis of the rows (nullptr: the row index)
  static void ExpandTable(const uint32_t* off, const uint16_t* krow, const float* kval, int ncols, int nrows, const double* time, int ia, double wa, Vec& tab, int numNodes = tab::kNumAccent)
  {
    tab.assign((size_t)nrows * ncols, 0.0);
    for (int pass = 0; pass < 2; ++pass)
    {
      const double w = pass == 0 ? 1.0 - wa : wa; if (w == 0.0) continue;
      const int node = ia + pass; if (node >= numNodes) continue;
      for (int c = 0; c < ncols; ++c)
      {
        const uint32_t k0 = off[(size_t)node * ncols + c], k1 = off[(size_t)node * ncols + c + 1];
        for (uint32_t k = k0; k + 1 < k1; ++k)
        {
          const int r0 = krow[k], r1 = krow[k + 1]; const double v0 = kval[k], v1 = kval[k + 1];
          const double t0 = time ? time[r0] : (double)r0, t1 = time ? time[r1] : (double)r1;
          const double slope = (v1 - v0) / (t1 - t0);   // one division per segment
          double* out = &tab[(size_t)c];
          if (time) for (int r = r0 + (k > k0 ? 1 : 0); r <= r1; ++r) out[(size_t)r * ncols] += w * (v0 + slope * (time[r] - t0));
          else for (int r = r0 + (k > k0 ? 1 : 0); r <= r1; ++r) out[(size_t)r * ncols] += w * (v0 + slope * ((double)r - t0));
        }
      }
    }
  }

  // modal drive, static port voltage and static output of one table row
  static void Derive(const ModeSet& S, const double* rr, Drv& d)
  {
    const ColSet& cs = S.cs; const int nc = cs.n, K = S.K; d.br.resize(K);
    int q = 0;
#if defined(_M_X64) || defined(__SSE2__)
    for (; q + 3 < K; q += 4)   // four independent sums side by side, each in the order of the scalar loop
    {
      const double* t = &cs.TK[(size_t)q * nc].re; const int w = 2 * nc;
      __m128d a0 = _mm_setzero_pd(), a1 = _mm_setzero_pd(), a2 = _mm_setzero_pd(), a3 = _mm_setzero_pd();
      for (int c = 0; c < nc; ++c)
      {
        const __m128d r = _mm_set1_pd(rr[c]);
        a0 = _mm_add_pd(a0, _mm_mul_pd(_mm_loadu_pd(t + 2 * c), r)); a1 = _mm_add_pd(a1, _mm_mul_pd(_mm_loadu_pd(t + w + 2 * c), r));
        a2 = _mm_add_pd(a2, _mm_mul_pd(_mm_loadu_pd(t + 2 * w + 2 * c), r)); a3 = _mm_add_pd(a3, _mm_mul_pd(_mm_loadu_pd(t + 3 * w + 2 * c), r));
      }
      _mm_storeu_pd(&d.br[q].re, a0); _mm_storeu_pd(&d.br[q + 1].re, a1); _mm_storeu_pd(&d.br[q + 2].re, a2); _mm_storeu_pd(&d.br[q + 3].re, a3);
    }
#endif
    for (; q < K; ++q) { double sr = 0, si = 0; const Cx* t = &cs.TK[(size_t)q * nc]; for (int c = 0; c < nc; ++c) { sr += t[c].re * rr[c]; si += t[c].im * rr[c]; } d.br[q] = {sr, si}; }
    for (int p = 0; p < kNp; ++p) { double v = 0; for (int c = 0; c < nc; ++c) v += cs.TC[(size_t)p * nc + c] * rr[c]; d.cr[p] = v; }
    double v = 0; for (int c = 0; c < nc; ++c) v += cs.TY[c] * rr[c]; d.yr = v;
    double vn = 0; for (int c = 0; c < nc; ++c) vn += cs.TN[c] * rr[c]; d.cn = vn;
  }
  static void LerpDrv(const Drv& a, const Drv& b, double fr, Drv& out)
  {
    const int K = (int)a.br.size(); out.br.resize(K);
    for (int q = 0; q < K; ++q) out.br[q] = {a.br[q].re + (b.br[q].re - a.br[q].re) * fr, a.br[q].im + (b.br[q].im - a.br[q].im) * fr};
    for (int p = 0; p < kNp; ++p) out.cr[p] = a.cr[p] + (b.cr[p] - a.cr[p]) * fr;
    out.yr = a.yr + (b.yr - a.yr) * fr; out.cn = a.cn + (b.cn - a.cn) * fr;
  }
  void FetchAudio(int row, Drv& d)
  {
    const int r = std::min(row / tab::kDecA, mM->nAud - 1);
    EnsureAudRows(r);
    Derive(mAud, &mAudTab[(size_t)r * mAud.cs.n], d);
  }

  // ---- lazy ring table (lazyRing): the 6 kHz rows of the ring stage (about 3600 rows x 14 columns) are read one after the other over the next 600 ms, so they are expanded and
  // given their residual sets in blocks of kLazyRows rows while they are read, not all at the trigger. The same operations per element in the same order as ExpandTable / AddResidualSet: bit-identical.
  static constexpr int kLazyRows = 64;
  struct LazyRing { bool on = false; const uint32_t* off = nullptr; const uint16_t* krow = nullptr; const float* kval = nullptr; int ncols = 0, nrows = 0, stride = 0, ia = 0, numNodes = 0, done = 0; double wa = 0.0; } mLazy;
  bool BeginLazyRing(const uint32_t* off, const uint16_t* krow, const float* kval, int ncols, int nrows, int ia, double wa, int numNodes)
  {
    const int stride = (int)mRing.size(); if (stride < ncols || nrows <= 0) { mLazy.on = false; return false; }
    mLazy = {true, off, krow, kval, ncols, nrows, stride, ia, numNodes, 0, wa};
    if ((int)mAudTab.size() != nrows * stride) mAudTab.assign((size_t)nrows * stride, 0.0);
    return true;
  }
  void EnsureAudRows(int r)
  {
    while (mLazy.on && mLazy.done <= r)
    {
      const int lo = mLazy.done, hi = std::min(lo + kLazyRows, mLazy.nrows);
      ExpandAudRows(lo, hi); ApplyRingSets(lo, hi);
      mLazy.done = hi; if (hi >= mLazy.nrows) mLazy.on = false;
    }
  }
  // first segment of a knot list whose rows reach lo (segment k runs from knot k to knot k + 1)
  static uint32_t FirstSegment(const uint16_t* krow, uint32_t k0, uint32_t k1, int lo)
  {
    uint32_t a = k0, b = k1; while (a < b) { const uint32_t m = (a + b) / 2; if ((int)krow[m] < lo) a = m + 1; else b = m; }
    return a > k0 ? a - 1 : k0;
  }
  void ExpandAudRows(int lo, int hi)
  {
    const LazyRing& L = mLazy; const int st = L.stride;
    std::fill(mAudTab.begin() + (size_t)lo * st, mAudTab.begin() + (size_t)hi * st, 0.0);
    for (int pass = 0; pass < 2; ++pass)
    {
      const double w = pass == 0 ? 1.0 - L.wa : L.wa; if (w == 0.0) continue;
      const int node = L.ia + pass; if (node >= L.numNodes) continue;
      for (int c = 0; c < L.ncols; ++c)
      {
        const uint32_t k0 = L.off[(size_t)node * L.ncols + c], k1 = L.off[(size_t)node * L.ncols + c + 1];
        double* out = &mAudTab[(size_t)c];
        for (uint32_t k = FirstSegment(L.krow, k0, k1, lo); k + 1 < k1; ++k)
        {
          const int r0 = L.krow[k], r1 = L.krow[k + 1]; if (r0 > hi - 1) break;
          const double v0 = L.kval[k], v1 = L.kval[k + 1], t0 = (double)r0, t1 = (double)r1, slope = (v1 - v0) / (t1 - t0);
          for (int r = std::max(r0 + (k > k0 ? 1 : 0), lo), re = std::min(r1, hi - 1); r <= re; ++r) out[(size_t)r * st] += w * (v0 + slope * ((double)r - t0));
        }
      }
    }
  }

  // the lightly damped resonator mode of the ring stage (the drum's tone)
  int RingMode() const
  {
    int best = 0; double bd = 1e18;
    for (int q = 0; q < mAud.K; ++q)
    {
      const Cx d = mAud.ED[(size_t)q]; const double w = std::atan2(d.im, d.re), damp = -std::log(std::hypot(d.re, d.im));
      if (w > 0.005 && damp < bd) { bd = damp; best = q; }
    }
    return best;
  }

  void WidenToRing()
  {
    const int n0 = tab::kModelsX[mCircuit].nActA, n1 = (int)mRing.size(); if (n1 == n0) return;
    const int rows = (int)(mAudTab.size() / n0); Vec w((size_t)rows * n1, 0.0);
    for (int r = 0; r < rows; ++r) for (int c = 0; c < n0; ++c) w[(size_t)r * n1 + c] = mAudTab[(size_t)r * n0 + c];
    mAudTab.swap(w);
  }

  // residual of a second hit minus residual from rest, blended over the gap (linear in ln gap) and the accent voltage, added onto the expanded tables
  // LT and HT above tuning 0.75: the tables of a hit from rest hold for every tuning; near the upper stop the residual of the circuit differs (808TomRestTables.h, zero up to kTuneZero)
  void AddRestResidual(double accentVolt)
  {
    using namespace restab;
    const int ci = mCircuit == 0 ? 0 : mCircuit == 4 ? 1 : -1;
    if (ci < 0 || !(mTuning > kTuneZero) || mNoRest) return;
    const int nF = kFineCols[ci], nA = kAudCols[ci], nC = nF + nA;
    if (nF != mM->nAct || nA != (int)mRing.size()) return;
    const double v = std::clamp(accentVolt, kAcc[0], kAcc[3]); int ia = 0; while (ia + 2 < 4 && v > kAcc[ia + 1]) ++ia; const double wa = (v - kAcc[ia]) / (kAcc[ia + 1] - kAcc[ia]);
    const double tn = std::min(mTuning, kTune[1]);
    const double w0 = tn <= kTune[0] ? (tn - kTuneZero) / (kTune[0] - kTuneZero) : (kTune[1] - tn) / (kTune[1] - kTune[0]), w1 = tn <= kTune[0] ? 0.0 : (tn - kTune[0]) / (kTune[1] - kTune[0]);
    for (int n = 0; n < 4; ++n)
    {
      const double w = (n & 1 ? wa : 1.0 - wa) * (n & 2 ? w1 : w0); if (w == 0.0) continue;
      AddResidualSet(w, kBlock[ci] + ((n >> 1) * 4 + ia + (n & 1)) * nC, nF, nA, kOff, kRow, kVal);
    }
  }

  // one stored residual set (columns of the fine rows, then of the 6 kHz rows; piecewise linear knots), weighted, onto the expanded tables
  // Value: float (scale == nullptr) or int16 with one scale per column
  // mode 0: all columns; 1: the fine columns only; 2: the ring columns only, rows rowLo .. rowHi - 1.
  // With mDefer (lazyRing) a call only records the set; the fine rows follow as the trigger stage reaches them (ApplyFineSets), the ring rows row range by row range (ApplyRingSets), in the same order of the sets.
  template <typename Value>
  void AddResidualSet(double w, int base, int nF, int nA, const uint32_t* off, const uint16_t* knotRow, const Value* knotVal, const float* scale = nullptr, int mode = 0, int rowLo = 0, int rowHi = 0x7fffffff)
  {
    if (mDefer && mNumResSets < kMaxResSets) { mResSets[mNumResSets++] = {w, base, nF, nA, off, knotRow, (const void*)knotVal, scale, std::is_same<Value, float>::value}; return; }
    for (int c = 0; c < nF + nA; ++c)
    {
      const bool fine = c < nF; if (mode == 1 && !fine) continue; if (mode == 2 && fine) continue;
      Vec& T = fine ? mFineTab : mAudTab; const int nc = fine ? nF : nA, col = fine ? c : c - nF, rows = (int)(T.size() / nc);
      const uint32_t k0 = off[base + c], k1 = off[base + c + 1];
      const double sc = scale ? (double)scale[base + c] : 1.0;
      for (uint32_t k = mode != 0 ? FirstSegment(knotRow, k0, k1, rowLo) : k0; k + 1 < k1; ++k)
      {
        const int r0 = knotRow[k], r1 = knotRow[k + 1]; if (mode != 0 && r0 > rowHi - 1) break;
        const double v0 = sc * (double)knotVal[k], v1 = sc * (double)knotVal[k + 1];
        const double t0 = fine ? mFineT[(size_t)r0] : (double)r0, t1 = fine ? mFineT[(size_t)r1] : (double)r1;
        const double slope = (v1 - v0) / (t1 - t0); double* out = &T[(size_t)col]; const int last = std::min(r1, rows - 1);
        if (fine) for (int r = std::max(r0 + (k > k0 ? 1 : 0), rowLo), re = std::min(last, rowHi - 1); r <= re; ++r) out[(size_t)r * nc] += w * (v0 + slope * (mFineT[(size_t)r] - t0));
        else for (int r = std::max(r0 + (k > k0 ? 1 : 0), rowLo), re = std::min(last, rowHi - 1); r <= re; ++r) out[(size_t)r * nc] += w * (v0 + slope * ((double)r - t0));
      }
    }
  }
  static constexpr int kMaxResSets = 32;
  struct ResSet { double w; int base, nF, nA; const uint32_t* off; const uint16_t* knotRow; const void* knotVal; const float* scale; bool isFloat; };
  ResSet mResSets[kMaxResSets]; int mNumResSets = 0, mFineDone = 0; bool mDefer = false;
  // the recorded residual sets onto the fine rows up to the one the trigger stage reads next (in blocks of kFineBlock rows: the same additions in the same order per row)
  static constexpr int kFineBlock = 64;
  struct FineSource { const uint32_t* off; const uint16_t* row; const float* val; int ncols, nrows, ia, numNodes; double wa; };
  FineSource mFineSrc{}; bool mFineLazy = false;
  // the fine table of a hit: at once, or (lazyRing) zeroed now and filled row block by row block in ApplyFineSets
  void BeginFine(const uint32_t* off, const uint16_t* krow, const float* kval, int ncols, int nrows, int ia, double wa, int numNodes)
  {
    mFineLazy = lazyRing; mFineDone = 0;
    if (!mFineLazy) { ExpandTable(off, krow, kval, ncols, nrows, mFineT.data(), ia, wa, mFineTab, numNodes); return; }
    mFineTab.assign((size_t)nrows * ncols, 0.0); mFineSrc = {off, krow, kval, ncols, nrows, ia, numNodes, wa};
  }
  // the rows lo .. hi - 1 of the fine table, with the operations of ExpandTable in the same order per row
  void ExpandFineRows(int lo, int hi)
  {
    const FineSource& f = mFineSrc; const double* time = mFineT.data();
    for (int pass = 0; pass < 2; ++pass)
    {
      const double w = pass == 0 ? 1.0 - f.wa : f.wa; if (w == 0.0) continue;
      const int node = f.ia + pass; if (node >= f.numNodes) continue;
      for (int c = 0; c < f.ncols; ++c)
      {
        const uint32_t k0 = f.off[(size_t)node * f.ncols + c], k1 = f.off[(size_t)node * f.ncols + c + 1];
        for (uint32_t k = FirstSegment(f.row, k0, k1, lo); k + 1 < k1; ++k)
        {
          const int r0 = f.row[k], r1 = f.row[k + 1]; if (r0 > hi - 1) break;
          const double v0 = f.val[k], v1 = f.val[k + 1], t0 = time[r0], t1 = time[r1];
          const double slope = (v1 - v0) / (t1 - t0);
          double* out = &mFineTab[(size_t)c];
          for (int r = std::max(r0 + (k > k0 ? 1 : 0), lo), re = std::min(r1, hi - 1); r <= re; ++r) out[(size_t)r * f.ncols] += w * (v0 + slope * (time[r] - t0));
        }
      }
    }
  }
  void ApplyFineSets(int row)
  {
    if (row < mFineDone) return;
    const int lo = mFineDone, hi = std::min(((row / kFineBlock) + 1) * kFineBlock, mFineLazy ? mFineSrc.nrows : 0x7fffffff);
    if (mFineLazy) ExpandFineRows(lo, hi);
    for (int i = 0; i < mNumResSets; ++i)
    {
      const ResSet& s = mResSets[i];
      if (s.isFloat) AddResidualSet(s.w, s.base, s.nF, s.nA, s.off, s.knotRow, (const float*)s.knotVal, s.scale, 1, lo, hi);
      else AddResidualSet(s.w, s.base, s.nF, s.nA, s.off, s.knotRow, (const int16_t*)s.knotVal, s.scale, 1, lo, hi);
    }
    mFineDone = hi;
  }
  // the recorded residual sets onto the ring rows lo .. hi - 1 (after ExpandAudRows of the same rows)
  void ApplyRingSets(int lo, int hi)
  {
    for (int i = 0; i < mNumResSets; ++i)
    {
      const ResSet& s = mResSets[i];
      if (s.isFloat) AddResidualSet(s.w, s.base, s.nF, s.nA, s.off, s.knotRow, (const float*)s.knotVal, s.scale, 2, lo, hi);
      else AddResidualSet(s.w, s.base, s.nF, s.nA, s.off, s.knotRow, (const int16_t*)s.knotVal, s.scale, 2, lo, hi);
    }
  }

  void AddRetrigResidual(double accentVolt)
  {
    using namespace retab;
    const int nF = kFineCols[mCircuit], nA = kAudCols[mCircuit], nC = nF + nA;
    if (nF != mM->nAct || nA != (int)mRing.size()) return;
    // Sets over the gap: single sets for short and long gaps; in between age levels with kNumPh sets spread over one ring period, picked by the phase the old ring really has now.
    const double g = std::clamp(mGap, kLevelGap[0], kLevelGap[kNumLevels - 1]), v = std::clamp(accentVolt, kAcc[0], kAcc[kNumAcc - 1]);
    int il = 0; while (il + 2 < kNumLevels && g > kLevelGap[il + 1]) ++il;
    int ia = 0; while (ia + 2 < kNumAcc && v > kAcc[ia + 1]) ++ia;
    const double wg = std::log(g / kLevelGap[il]) / std::log(kLevelGap[il + 1] / kLevelGap[il]), wa = (v - kAcc[ia]) / (kAcc[ia + 1] - kAcc[ia]);
    const double tn = std::clamp(mTuning, kTune[0], kTune[kNumTune - 1]); int it = 0; while (it + 2 < kNumTune && tn > kTune[it + 1]) ++it; const double wt = (tn - kTune[it]) / (kTune[it + 1] - kTune[it]);
    const int q = RingMode(); const cplx yq = cplx(mAud.OvM[(size_t)q].re, mAud.OvM[(size_t)q].im) * cplx(mEta[(size_t)q].re, mEta[(size_t)q].im); const double theta = std::arg(yq);   // phase of the output contribution: does not depend on the eigenvector scaling
    for (int n = 0; n < 8; ++n)
    {
      const double wn = (n & 2 ? wg : 1.0 - wg) * (n & 1 ? wa : 1.0 - wa) * (n & 4 ? wt : 1.0 - wt); if (wn == 0.0) continue;
      const int level = il + ((n >> 1) & 1), ac = ia + (n & 1), tu = it + (n >> 2), first = kLevelSet[level], count = kLevelSet[level + 1] - first;
      int s0 = first, s1 = first; double ws = 0.0;
      if (count > 1)
      {   // the two sets whose phase encloses the present one
        const float* th = &kTheta[((mCircuit * kNumTune + tu) * kNumPhLevels + (level - kFirstPhLevel)) * kNumAcc * kNumPh + ac * kNumPh];
        double below = 1e9, above = 1e9;
        for (int p = 0; p < kNumPh; ++p)
        {
          double d = std::fmod(theta - th[p], 2.0 * kPi); if (d < 0.0) d += 2.0 * kPi;
          if (d < below) { below = d; s0 = first + p; }
          if (2.0 * kPi - d < above) { above = 2.0 * kPi - d; s1 = first + p; }
        }
        ws = below / std::max(below + above, 1e-12);
      }
      for (int side = 0; side < 2; ++side)
        if (const double w = wn * (side ? ws : 1.0 - ws); w != 0.0) AddResidualSet(w, kBlock[mCircuit][tu] + ((side ? s1 : s0) * kNumAcc + ac) * nC, nF, nA, kOff, kRow, kVal, kScale);
    }
  }

  // output voltage (relative to the rest level) at the current state; d = static part of the table row
  double OutputOf(const ModeSet& S, const Drv& d) const
  {
    double yo = d.yr;
    for (int p = 0; p < kNp; ++p) yo += S.Og[p] * mG[p];
    for (int q = 0; q < S.K; ++q) yo += S.OvM[q].re * mEta[q].re - S.OvM[q].im * mEta[q].im;
    return yo;
  }

#if defined(_M_X64) || defined(__SSE2__)
  // acc + f * b for complex values held as (re, im): (acc + f.re * b) then the part with f.im
  static __m128d AddProduct(__m128d acc, const Cx& f, __m128d b, __m128d negLo)
  {
    acc = _mm_add_pd(acc, _mm_mul_pd(_mm_set1_pd(f.re), b));
    return _mm_add_pd(acc, _mm_xor_pd(_mm_mul_pd(_mm_set1_pd(f.im), _mm_shuffle_pd(b, b, 1)), negLo));
  }
  // d * x + f * b
  static __m128d StepMode(__m128d x, const Cx& d, const Cx& f, __m128d b, __m128d negLo)
  {
    const __m128d p = _mm_mul_pd(_mm_set1_pd(d.re), x), r = _mm_xor_pd(_mm_mul_pd(_mm_set1_pd(d.im), _mm_shuffle_pd(x, x, 1)), negLo);
    return AddProduct(_mm_add_pd(p, r), f, b, negLo);
  }
#endif

  // the two diode currents of one step, third port current zero (mVop: its control voltage, for the stage hand-over)
  void SolveDiodes(int e, const ModeSet& S, const double* vB, double* gg)
  {
    const double* Jl = &S.Jl[e * kNp * kNp];
    for (int p = 0; p < 2; ++p) { gg[p] = 2.0 * mG[p] - mGOld[p]; mGOld[p] = mG[p]; }
    mGOld[2] = mG[2]; gg[2] = 0.0;
    for (int it = 0; it < 60; ++it)
    {
      double res[2], A[2][2], gmax = 0;
      for (int p = 0; p < 2; ++p)
      {
        const double v = vB[p] + Jl[p * kNp] * gg[0] + Jl[p * kNp + 1] * gg[1];
        double i, gd; DiodeIG(mPorts[p], v, i, gd); res[p] = gg[p] - (i - mPorts[p].i0); gmax = std::max(gmax, std::fabs(gg[p]));
        for (int c = 0; c < 2; ++c) A[p][c] = (p == c ? 1.0 : 0.0) - gd * Jl[p * kNp + c];
      }
      if (std::max(std::fabs(res[0]), std::fabs(res[1])) < 1e-14 + 1e-10 * gmax) break;
      const double det = 1.0 / (A[0][0] * A[1][1] - A[0][1] * A[1][0]);
      gg[0] -= det * (A[1][1] * res[0] - A[0][1] * res[1]); gg[1] -= det * (A[0][0] * res[1] - A[1][0] * res[0]);
    }
    mVop = vB[2] + Jl[2 * kNp] * gg[0] + Jl[2 * kNp + 1] * gg[1];
  }

  // the three port currents of one step: vB / vN = port and clamp-node voltages without the currents of this step
  void SolvePorts(const ModeSet& S, int e, const double* vB, double vN, double* gg)
  {
    // start value: the currents extrapolated from the last two steps (they only move the Newton start; convergence criterion as before)
    for (int p = 0; p < kNp; ++p) { gg[p] = 2.0 * mG[p] - mGOld[p]; mGOld[p] = mG[p]; }
    const double* Jn = &S.Jn[e * kNp]; const double* Jl = &S.Jl[e * kNp * kNp];
    for (int it = 0; it < 60; ++it)
    {
      double res[kNp], A[kNp][kNp], worst = 0, gmax = 0;
      for (int p = 0; p < kNp; ++p)
      {
        double v = vB[p]; for (int c = 0; c < kNp; ++c) v += Jl[p * kNp + c] * gg[c];
        double i, gd; const Port& pt = p < 2 ? mPorts[p] : S.op; PortIG(pt, v, i, gd); res[p] = gg[p] - (i - pt.i0); if (p == 2) mVop = v; worst = std::max(worst, std::fabs(res[p])); gmax = std::max(gmax, std::fabs(gg[p]));
        for (int c = 0; c < kNp; ++c) A[p][c] = (p == c ? 1.0 : 0.0) - gd * Jl[p * kNp + c];
      }
      double vn = vN; for (int c = 0; c < kNp; ++c) vn += Jn[c] * gg[c];
      {   // clamp current of the third port
        double ic, gc; ClampIG(vn, ic, gc); res[2] -= ic; worst = std::max(worst, std::fabs(res[2])); for (int c = 0; c < kNp; ++c) A[2][c] -= gc * Jn[c];
        worst = std::max(std::max(std::fabs(res[0]), std::fabs(res[1])), std::fabs(res[2]));
      }
      if (worst < 1e-14 + 1e-10 * gmax) break;
      // A dg = -res (3 x 3, elimination without pivoting: the diagonal dominates)
      const double i0 = 1.0 / A[0][0], m1 = A[1][0] * i0, m2 = A[2][0] * i0;
      const double b11 = A[1][1] - m1 * A[0][1], b12 = A[1][2] - m1 * A[0][2], b21 = A[2][1] - m2 * A[0][1], b22 = A[2][2] - m2 * A[0][2];
      const double r0 = -res[0], r1 = -res[1] - m1 * r0, r2 = -res[2] - m2 * r0;
      const double i1 = 1.0 / b11, m3 = b21 * i1;
      double dg[kNp];
      dg[2] = (r2 - m3 * r1) / (b22 - m3 * b12); dg[1] = (r1 - b12 * dg[2]) * i1; dg[0] = (r0 - A[0][1] * dg[1] - A[0][2] * dg[2]) * i0;
      // the tanh of the op-amp: the control voltage moves by at most two thermal units per iteration
      const double dv = Jl[2 * kNp] * dg[0] + Jl[2 * kNp + 1] * dg[1] + Jl[2 * kNp + 2] * dg[2], lim = 2.0 * mPorts[2].vte, scd = std::fabs(dv) > lim ? lim / std::fabs(dv) : 1.0;
      const double sc = std::min(scd, ClampLimit(vn, Jn[0] * dg[0] + Jn[1] * dg[1] + Jn[2] * dg[2]));
      for (int p = 0; p < kNp; ++p) gg[p] += sc * dg[p];
    }
  }

  // One step: modal update with the Newton solution of the three port currents (mG holds the currents of the previous step). dCur = drive of this step.
  void CoreStep(const ModeSet& S, int e, const Drv& dCur)
  {
    const int K = S.K; mEtaBase.resize(K); const Cx* ed = &S.ED[(size_t)e * K]; const Cx* ph = &S.PH[(size_t)e * K]; const Cx* ph0 = &S.PH0[(size_t)e * K]; const double* Jl = &S.Jl[e * kNp * kNp];
#if defined(_M_X64) || defined(__SSE2__)
    // one register per mode (real, imaginary): the same operations in the same order as the scalar loop
    static_assert(sizeof(Cx) == 2 * sizeof(double), "Cx layout");
    const __m128d negLo = _mm_set_pd(0.0, -0.0), g0 = _mm_set1_pd(mG[0]), g1 = _mm_set1_pd(mG[1]), g2 = _mm_set1_pd(mG[2]);
    for (int q = 0; q < K; ++q)
    {
      __m128d b = _mm_loadu_pd(&mUPrev[q].re);
      b = _mm_add_pd(b, _mm_mul_pd(_mm_loadu_pd(&S.Bm[(size_t)q * kNp].re), g0));
      b = _mm_add_pd(b, _mm_mul_pd(_mm_loadu_pd(&S.Bm[(size_t)q * kNp + 1].re), g1));
      b = _mm_add_pd(b, _mm_mul_pd(_mm_loadu_pd(&S.Bm[(size_t)q * kNp + 2].re), g2));
      _mm_storeu_pd(&mEtaBase[q].re, AddProduct(StepMode(_mm_loadu_pd(&mEta[q].re), ed[q], ph0[q], b, negLo), ph[q], _mm_loadu_pd(&dCur.br[q].re), negLo));
    }
#else
    for (int q = 0; q < K; ++q)
    {
      double br = mUPrev[q].re, bi = mUPrev[q].im;
      for (int p = 0; p < kNp; ++p) { const Cx b = S.Bm[(size_t)q * kNp + p]; br += b.re * mG[p]; bi += b.im * mG[p]; }
      const Cx x = mEta[q], d = ed[q], f = ph0[q], f1 = ph[q], u = dCur.br[q];
      mEtaBase[q] = {d.re * x.re - d.im * x.im + f.re * br - f.im * bi + f1.re * u.re - f1.im * u.im, d.re * x.im + d.im * x.re + f.re * bi + f.im * br + f1.re * u.im + f1.im * u.re};
    }
#endif
    double vB[kNp];
    for (int p = 0; p < kNp; ++p) { double vp = mPorts[p].v0 + dCur.cr[p]; for (int q = 0; q < K; ++q) vp += S.PhiM[(size_t)p * K + q].re * mEtaBase[q].re - S.PhiM[(size_t)p * K + q].im * mEtaBase[q].im; vB[p] = vp; }
    double gg[kNp];
    // ring stage with the op-amp in its linear range: the remainder of its current is below 1e-13 A, only the diodes are solved
    if (&S == &mAud && std::fabs(mG[2]) < 1e-12 && std::fabs(vB[2] + Jl[2 * kNp] * mG[0] + Jl[2 * kNp + 1] * mG[1] - S.op.v0) < 2e-3 * S.op.vte) SolveDiodes(e, S, vB, gg);
    else
    {
      double vN = mRestN + dCur.cn; for (int q = 0; q < K; ++q) vN += S.PhiN[q].re * mEtaBase[q].re - S.PhiN[q].im * mEtaBase[q].im;
      SolvePorts(S, e, vB, vN, gg);
    }
#if defined(_M_X64) || defined(__SSE2__)
    const __m128d h0 = _mm_set1_pd(gg[0]), h1 = _mm_set1_pd(gg[1]), h2 = _mm_set1_pd(gg[2]);
    for (int q = 0; q < K; ++q)
    {
      __m128d b = _mm_add_pd(_mm_setzero_pd(), _mm_mul_pd(_mm_loadu_pd(&S.Bm[(size_t)q * kNp].re), h0));
      b = _mm_add_pd(b, _mm_mul_pd(_mm_loadu_pd(&S.Bm[(size_t)q * kNp + 1].re), h1));
      b = _mm_add_pd(b, _mm_mul_pd(_mm_loadu_pd(&S.Bm[(size_t)q * kNp + 2].re), h2));
      _mm_storeu_pd(&mEta[q].re, AddProduct(_mm_loadu_pd(&mEtaBase[q].re), ph[q], b, negLo));
    }
#else
    for (int q = 0; q < K; ++q)
    {
      double br = 0, bi = 0; for (int p = 0; p < kNp; ++p) { const Cx b = S.Bm[(size_t)q * kNp + p]; br += b.re * gg[p]; bi += b.im * gg[p]; }
      const Cx f = ph[q]; mEta[q] = {mEtaBase[q].re + f.re * br - f.im * bi, mEtaBase[q].im + f.re * bi + f.im * br};
    }
#endif
    for (int p = 0; p < kNp; ++p) mG[p] = gg[p]; mUPrev = dCur.br;
  }

#if defined(_M_X64) || defined(__SSE2__)
  static double HSum(__m128d v) { return _mm_cvtsd_f64(_mm_add_sd(v, _mm_unpackhi_pd(v, v))); }
  // Derive for an all-real set: two modes per register
  static void DeriveReal(const ModeSet& S, const double* rr, Drv& d)
  {
    const ColSet& cs = S.cs; const int nc = cs.n, Kp = S.Kp; d.rr.resize(Kp); double* out = d.rr.data();
    int q = 0;
    for (; q + 7 < Kp; q += 8)
    {
      __m128d a0 = _mm_setzero_pd(), a1 = a0, a2 = a0, a3 = a0;
      for (int c = 0; c < nc; ++c)
      {
        const double* t = &S.rTK[(size_t)c * Kp + q]; const __m128d r = _mm_set1_pd(rr[c]);
        a0 = _mm_add_pd(a0, _mm_mul_pd(_mm_loadu_pd(t), r)); a1 = _mm_add_pd(a1, _mm_mul_pd(_mm_loadu_pd(t + 2), r));
        a2 = _mm_add_pd(a2, _mm_mul_pd(_mm_loadu_pd(t + 4), r)); a3 = _mm_add_pd(a3, _mm_mul_pd(_mm_loadu_pd(t + 6), r));
      }
      _mm_storeu_pd(out + q, a0); _mm_storeu_pd(out + q + 2, a1); _mm_storeu_pd(out + q + 4, a2); _mm_storeu_pd(out + q + 6, a3);
    }
    for (; q < Kp; q += 2) { __m128d a = _mm_setzero_pd(); for (int c = 0; c < nc; ++c) a = _mm_add_pd(a, _mm_mul_pd(_mm_loadu_pd(&S.rTK[(size_t)c * Kp + q]), _mm_set1_pd(rr[c]))); _mm_storeu_pd(out + q, a); }
    double c0 = 0, c1 = 0, c2 = 0, y = 0, vn = 0;
    for (int c = 0; c < nc; ++c) { const double x = rr[c]; c0 += cs.TC[c] * x; c1 += cs.TC[(size_t)nc + c] * x; c2 += cs.TC[(size_t)2 * nc + c] * x; y += cs.TY[c] * x; vn += cs.TN[c] * x; }
    d.cr[0] = c0; d.cr[1] = c1; d.cr[2] = c2; d.yr = y; d.cn = vn;
  }
  // CoreStep for an all-real set; state in mR, previous drive in mRUPrev
  void CoreStepReal(const ModeSet& S, int e, const Drv& dCur)
  {
    const int Kp = S.Kp; const double* ed = &S.rED[(size_t)e * Kp]; const double* ph = &S.rPH[(size_t)e * Kp]; const double* ph0 = &S.rPH0[(size_t)e * Kp];
    const double* B0 = S.rBm.data(); const double* B1 = B0 + Kp; const double* B2 = B1 + Kp;
    const double* P0 = S.rPhi.data(); const double* P1 = P0 + Kp; const double* P2 = P1 + Kp; const double* PN = S.rPhiN.data();
    const __m128d g0 = _mm_set1_pd(mG[0]), g1 = _mm_set1_pd(mG[1]), g2 = _mm_set1_pd(mG[2]);
    __m128d v0 = _mm_setzero_pd(), v1 = v0, v2 = v0, vn = v0;
    for (int q = 0; q < Kp; q += 2)
    {
      __m128d b = _mm_loadu_pd(&mRUPrev[q]);
      b = _mm_add_pd(b, _mm_mul_pd(_mm_loadu_pd(B0 + q), g0)); b = _mm_add_pd(b, _mm_mul_pd(_mm_loadu_pd(B1 + q), g1)); b = _mm_add_pd(b, _mm_mul_pd(_mm_loadu_pd(B2 + q), g2));
      const __m128d x = _mm_add_pd(_mm_add_pd(_mm_mul_pd(_mm_loadu_pd(ed + q), _mm_loadu_pd(&mR[q])), _mm_mul_pd(_mm_loadu_pd(ph0 + q), b)), _mm_mul_pd(_mm_loadu_pd(ph + q), _mm_loadu_pd(&dCur.rr[q])));
      _mm_storeu_pd(&mRBase[q], x);
      v0 = _mm_add_pd(v0, _mm_mul_pd(_mm_loadu_pd(P0 + q), x)); v1 = _mm_add_pd(v1, _mm_mul_pd(_mm_loadu_pd(P1 + q), x));
      v2 = _mm_add_pd(v2, _mm_mul_pd(_mm_loadu_pd(P2 + q), x)); vn = _mm_add_pd(vn, _mm_mul_pd(_mm_loadu_pd(PN + q), x));
    }
    const double vB[kNp] = {mPorts[0].v0 + dCur.cr[0] + HSum(v0), mPorts[1].v0 + dCur.cr[1] + HSum(v1), mPorts[2].v0 + dCur.cr[2] + HSum(v2)};
    double gg[kNp]; SolvePorts(S, e, vB, mRestN + dCur.cn + HSum(vn), gg);
    const __m128d h0 = _mm_set1_pd(gg[0]), h1 = _mm_set1_pd(gg[1]), h2 = _mm_set1_pd(gg[2]);
    for (int q = 0; q < Kp; q += 2)
    {
      const __m128d b = _mm_add_pd(_mm_add_pd(_mm_mul_pd(_mm_loadu_pd(B0 + q), h0), _mm_mul_pd(_mm_loadu_pd(B1 + q), h1)), _mm_mul_pd(_mm_loadu_pd(B2 + q), h2));
      _mm_storeu_pd(&mR[q], _mm_add_pd(_mm_loadu_pd(&mRBase[q]), _mm_mul_pd(_mm_loadu_pd(ph + q), b)));
    }
    for (int p = 0; p < kNp; ++p) mG[p] = gg[p]; mRUPrev = dCur.rr;
  }
#endif
#ifdef TOMFAST_AVX2
  // the same three kernels with four modes per register; every function clears the upper halves before it returns
  static double HSum4(__m256d v) { const __m128d a = _mm_add_pd(_mm256_castpd256_pd128(v), _mm256_extractf128_pd(v, 1)); return _mm_cvtsd_f64(_mm_add_sd(a, _mm_unpackhi_pd(a, a))); }
  static void DeriveReal4(const ModeSet& S, const double* rr, Drv& d)
  {
    const ColSet& cs = S.cs; const int nc = cs.n, Kp = S.Kp; d.rr.resize(Kp); double* out = d.rr.data();
    int q = 0;
    for (; q + 15 < Kp; q += 16)
    {
      __m256d a0 = _mm256_setzero_pd(), a1 = a0, a2 = a0, a3 = a0;
      for (int c = 0; c < nc; ++c)
      {
        const double* t = &S.rTK[(size_t)c * Kp + q]; const __m256d r = _mm256_broadcast_sd(rr + c);
        a0 = _mm256_fmadd_pd(_mm256_loadu_pd(t), r, a0); a1 = _mm256_fmadd_pd(_mm256_loadu_pd(t + 4), r, a1);
        a2 = _mm256_fmadd_pd(_mm256_loadu_pd(t + 8), r, a2); a3 = _mm256_fmadd_pd(_mm256_loadu_pd(t + 12), r, a3);
      }
      _mm256_storeu_pd(out + q, a0); _mm256_storeu_pd(out + q + 4, a1); _mm256_storeu_pd(out + q + 8, a2); _mm256_storeu_pd(out + q + 12, a3);
    }
    for (; q < Kp; q += 4) { __m256d a = _mm256_setzero_pd(); for (int c = 0; c < nc; ++c) a = _mm256_fmadd_pd(_mm256_loadu_pd(&S.rTK[(size_t)c * Kp + q]), _mm256_broadcast_sd(rr + c), a); _mm256_storeu_pd(out + q, a); }
    _mm256_zeroupper();
    double c0 = 0, c1 = 0, c2 = 0, y = 0, vn = 0;
    for (int c = 0; c < nc; ++c) { const double x = rr[c]; c0 += cs.TC[c] * x; c1 += cs.TC[(size_t)nc + c] * x; c2 += cs.TC[(size_t)2 * nc + c] * x; y += cs.TY[c] * x; vn += cs.TN[c] * x; }
    d.cr[0] = c0; d.cr[1] = c1; d.cr[2] = c2; d.yr = y; d.cn = vn;
  }
  void CoreStepReal4(const ModeSet& S, int e, const Drv& dCur)
  {
    const int Kp = S.Kp; const double* ed = &S.rED[(size_t)e * Kp]; const double* ph = &S.rPH[(size_t)e * Kp]; const double* ph0 = &S.rPH0[(size_t)e * Kp];
    const double* B0 = S.rBm.data(); const double* B1 = B0 + Kp; const double* B2 = B1 + Kp;
    const double* P0 = S.rPhi.data(); const double* P1 = P0 + Kp; const double* P2 = P1 + Kp; const double* PN = S.rPhiN.data();
    double vB[kNp], vn0;
    {
      const __m256d g0 = _mm256_broadcast_sd(mG), g1 = _mm256_broadcast_sd(mG + 1), g2 = _mm256_broadcast_sd(mG + 2);
      __m256d v0 = _mm256_setzero_pd(), v1 = v0, v2 = v0, vn = v0;
      for (int q = 0; q < Kp; q += 4)
      {
        __m256d b = _mm256_loadu_pd(&mRUPrev[q]);
        b = _mm256_fmadd_pd(_mm256_loadu_pd(B0 + q), g0, b); b = _mm256_fmadd_pd(_mm256_loadu_pd(B1 + q), g1, b); b = _mm256_fmadd_pd(_mm256_loadu_pd(B2 + q), g2, b);
        const __m256d x = _mm256_fmadd_pd(_mm256_loadu_pd(ed + q), _mm256_loadu_pd(&mR[q]), _mm256_fmadd_pd(_mm256_loadu_pd(ph0 + q), b, _mm256_mul_pd(_mm256_loadu_pd(ph + q), _mm256_loadu_pd(&dCur.rr[q]))));
        _mm256_storeu_pd(&mRBase[q], x);
        v0 = _mm256_fmadd_pd(_mm256_loadu_pd(P0 + q), x, v0); v1 = _mm256_fmadd_pd(_mm256_loadu_pd(P1 + q), x, v1);
        v2 = _mm256_fmadd_pd(_mm256_loadu_pd(P2 + q), x, v2); vn = _mm256_fmadd_pd(_mm256_loadu_pd(PN + q), x, vn);
      }
      vB[0] = mPorts[0].v0 + dCur.cr[0] + HSum4(v0); vB[1] = mPorts[1].v0 + dCur.cr[1] + HSum4(v1); vB[2] = mPorts[2].v0 + dCur.cr[2] + HSum4(v2); vn0 = mRestN + dCur.cn + HSum4(vn);
      _mm256_zeroupper();
    }
    double gg[kNp]; SolvePorts(S, e, vB, vn0, gg);
    {
      const __m256d h0 = _mm256_broadcast_sd(gg), h1 = _mm256_broadcast_sd(gg + 1), h2 = _mm256_broadcast_sd(gg + 2);
      for (int q = 0; q < Kp; q += 4)
      {
        const __m256d b = _mm256_fmadd_pd(_mm256_loadu_pd(B2 + q), h2, _mm256_fmadd_pd(_mm256_loadu_pd(B1 + q), h1, _mm256_mul_pd(_mm256_loadu_pd(B0 + q), h0)));
        _mm256_storeu_pd(&mR[q], _mm256_fmadd_pd(_mm256_loadu_pd(ph + q), b, _mm256_loadu_pd(&mRBase[q])));
      }
      _mm256_zeroupper();
    }
    for (int p = 0; p < kNp; ++p) mG[p] = gg[p]; mRUPrev = dCur.rr;
  }
#endif
#ifdef TOMFAST_SSE2
  double OutputReal(const ModeSet& S, const Drv& d) const
  {
    double yo = d.yr; for (int p = 0; p < kNp; ++p) yo += S.Og[p] * mG[p];
    __m128d a = _mm_setzero_pd(); for (int q = 0; q < S.Kp; q += 2) a = _mm_add_pd(a, _mm_mul_pd(_mm_loadu_pd(&S.rOv[q]), _mm_loadu_pd(&mR[q])));
    return yo + HSum(a);
  }
#endif
  // the trigger stage keeps its state in mR; mEta is brought up to date when the stage is left
  void SyncReal() { if (mRealStage) { for (int q = 0; q < mFine.K; ++q) mEta[q] = {mR[q], 0.0}; mRealStage = false; } }

  // the trigger stage (all modes): integrated from the rest state over the non-uniform raster, one table row per step; the output is read at the 48 kHz instants.
  // It runs along with the output (RunTriggerStage(j) before sample j is read), so that a hit costs no more in its first block than that block needs.
  void StartTriggerStage()
  {
    const ModelData& M = *mM;
    mUPrev.assign((size_t)mFine.K, Cx{});
    if (mKeep)
    {   // the ringing (slow) modes go back into the set of all modes; the diode currents stay
      ToTrigger();
    }
    else { mEta.assign(mFine.K, Cx{}); for (int p = 0; p < kNp; ++p) mG[p] = mGOld[p] = 0.0; mAtTrigger = 0.0; }
    mRealStage = mFine.real;
    if (mRealStage) { mR.assign((size_t)mFine.Kp, 0.0); mRBase = mR; mRUPrev = mR; for (int q = 0; q < mFine.K; ++q) mR[q] = mEta[q].re; }
    mPreOut.assign((int)std::lround(M.tdump * kFs), 0.0); mStageS = 1; mStageJ = 1; mStageT = 0.0; mStageY = 0.0;
  }
  // fine steps until output sample j (1 .. nPre) exists; with j = nPre all remaining steps and the handover of the slow modes to the ring stage
  void RunTriggerStage(int j)
  {
    const ModelData& M = *mM; const int nPre = (int)mPreOut.size(); const double ratio = kFineFs / kFs;   // fine samples per 48 kHz sample
    for (; mStageS <= M.nFine && (mStageJ <= j || j >= nPre); ++mStageS)
    {
      const int s = mStageS;
      if (mNumResSets > 0 || mFineLazy) ApplyFineSets(s - 1);
      const double* row = &mFineTab[(size_t)(s - 1) * mFine.cs.n];
      double y;
#ifdef TOMFAST_SSE2
      if (mRealStage)
      {
#ifdef TOMFAST_AVX2
        if (LanesAvailable909()) { DeriveReal4(mFine, row, mStageD); CoreStepReal4(mFine, M.fExp[s - 1], mStageD); }
        else
#endif
        { DeriveReal(mFine, row, mStageD); CoreStepReal(mFine, M.fExp[s - 1], mStageD); }
        y = OutputReal(mFine, mStageD);
      }
      else
#endif
      { Derive(mFine, row, mStageD); CoreStep(mFine, M.fExp[s - 1], mStageD); y = OutputOf(mFine, mStageD); }
      const double t = mFineT[s - 1];
      for (; mStageJ <= nPre && (double)mStageJ * ratio <= t + 1e-9; ++mStageJ) mPreOut[mStageJ - 1] = mStageY + (y - mStageY) * ((double)mStageJ * ratio - mStageT) / (t - mStageT);   // linear between the step ends
      mStageT = t; mStageY = y;
    }
    if (j >= nPre)
    {
      ToRing(); mUPrev = mDA.br;   // the ring stage starts from its own drive
    }
  }

  const ModelData* mM = nullptr;
  bool mReady = false, mActive = false, mKeep = false, mNoRest = false;   // mNoRest: table generator only
  double mGap = 0.0, mLast = 0.0, mAtTrigger = 0.0;
  int mCircuit = -1, mPreIdx = 0, mS = 0, mSA = 0, mSB = 0;
  double mTuning = -1.0, mLevel = -1.0;
  std::vector<Port> mPorts;
  std::vector<Cx> mEta, mEtaBase, mUPrev;
  Vec mR, mRBase, mRUPrev; bool mRealStage = false;   // trigger stage of an all-real mode set
  double mG[kNp] = {}, mGOld[kNp] = {};
  ModeSet mFine, mAud; std::vector<cplx> mF2A1, mF2A2, mA2F1, mA2F2; double mVop = 0.0, mRestN = 0.0;
  Vec mFineT, mFineTab, mAudTab, mPreOut;
  std::vector<int> mRing;
  Drv mDA, mDB, mDCur, mStageD;
  std::vector<Cx> mSlow; int mStageS = 1, mStageJ = 1; double mStageT = 0.0, mStageY = 0.0;
};

}  // namespace tomfast
}  // namespace dgg
