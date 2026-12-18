// Radau IIA (order 5, three stages) for the DAE  d q(x)/dt + f(x, t) = 0  of an n909::Net block, used by the block runner of PartNet (909NetPart.h) between comparator events.
// Residual and Jacobian come from Net::assemble: with stepIndex 0 (backward Euler), dt = 1 and empty charge history the assembled system is A x - B = f(x, t) + Q(x) where Q are the charge rows
// (+q at node a, -q at node b of every charge slot), and A = G + C / dt, so two assemblies (dt = 1, 2) give f, Q, G = df/dx and C = dQ/dx at a point. Junction limiting is off (g_noLimit).
// Stage equations (A^-1 form):  sum_k Ai_ik (Q(X_k) - Q_n) + h f(X_i, t_i) = 0. Simplified Newton with G, C frozen at the start of the step; (V^-1 x I) diagonalises the iteration matrix
// into one real system (lam1 C / h + G) and one complex system (lam2 C / h + G) (the third is the conjugate), both factored once per step on the sparse structure of the circuit matrix.
#pragma once
#include "909Net.h"
#include "radau_const.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <vector>

namespace rad {
using cd = std::complex<double>;
struct Params {
  double rtol = 1e-3, atolV = 1e-4, atolI = 1e-10;
  double h0 = 1e-6, hMax = 1e-3, hMin = 1e-11;
  int nitMax = 7; double fnewt = 0.03, thet = 0.001;   // thet: the Jacobian of the step before is reused while the Newton convergence rate theta of the last step was below it
  double safe = 0.9, facl = 5.0, facr = 1.0 / 8.0;
  double bypass = 1e-4;   // device bypass tolerance of the residual evaluations (separate records per stage; Net::withBypass)
  long maxAttempts = 50000000;
  double dmaxConv = 1.0;   // the largest scaled increment of the last iteration must be below this (the rate-based test of Radau5 alone accepts a step with a 7-fold tolerance increment)
};

// complex sparse LU on the structure of n909::Net::sp (same loops as Net::spRefactor / spSolve, no generated kernel)
struct CLU {
  std::vector<cd> lx, ux, d, w, y;
  bool refactor(const n909::Net::SparseLU& sp, const std::vector<cd>& M)
  {
    const int n = sp.n; if ((int)d.size() != n) { d.assign(n, 0); w.assign(n, 0); y.assign(n, 0); } lx.resize(sp.li.size()); ux.resize(sp.ui.size());
    cd* ww = w.data();
    for (int k = 0; k < n; ++k) {
      const int c = sp.q[k];
      for (int e = sp.acp[c]; e < sp.acp[c + 1]; ++e) { const int r = sp.ari[e]; ww[sp.pinv[r]] = M[(size_t)r * n + c]; }
      for (int e = sp.up[k]; e < sp.up[k + 1]; ++e) { const int j = sp.ui[e]; const cd xj = ww[j]; ux[e] = xj; for (int f = sp.lp[j]; f < sp.lp[j + 1]; ++f) ww[sp.li[f]] -= lx[f] * xj; }
      const cd piv = ww[k]; double mx = std::abs(piv); for (int f = sp.lp[k]; f < sp.lp[k + 1]; ++f) mx = std::max(mx, std::abs(ww[sp.li[f]]));
      const bool bad = !(std::abs(piv) >= 1e-3 * mx) || std::abs(piv) < 1e-30 || !std::isfinite(piv.real());
      if (!bad) { d[k] = piv; for (int f = sp.lp[k]; f < sp.lp[k + 1]; ++f) lx[f] = ww[sp.li[f]] / piv; }
      for (int e = sp.up[k]; e < sp.up[k + 1]; ++e) ww[sp.ui[e]] = 0.0;
      ww[k] = 0.0; for (int f = sp.lp[k]; f < sp.lp[k + 1]; ++f) ww[sp.li[f]] = 0.0;
      if (bad) { std::fill(w.begin(), w.end(), cd(0)); return false; }
    }
    return true;
  }
  void solve(const n909::Net::SparseLU& sp, const std::vector<cd>& b, std::vector<cd>& sol)
  {
    const int n = sp.n; sol.assign(n, 0.0); cd* yy = y.data();
    for (int i = 0; i < n; ++i) yy[sp.pinv[i]] = b[i];
    for (int k = 0; k < n; ++k) { const cd yk = yy[k]; if (yk != cd(0)) for (int f = sp.lp[k]; f < sp.lp[k + 1]; ++f) yy[sp.li[f]] -= lx[f] * yk; }
    for (int k = n - 1; k >= 0; --k) { yy[k] /= d[k]; const cd yk = yy[k]; for (int e = sp.up[k]; e < sp.up[k + 1]; ++e) yy[sp.ui[e]] -= ux[e] * yk; }
    for (int k = 0; k < n; ++k) sol[sp.q[k]] = yy[k];
  }
};

struct StepRec {   // accepted step: collocation polynomial through (0, x_n), (c_i, X_i)
  double t = 0, h = 0; std::vector<double> x0, X[3]; bool valid = false;
  double eval(int comp, double s) const
  {
    const double sn[4] = {0.0, radau5::kC[0], radau5::kC[1], 1.0}; const double yv[4] = {x0[comp], X[0][comp], X[1][comp], X[2][comp]}; double r = 0.0;
    for (int j = 0; j < 4; ++j) { double l = 1.0; for (int m = 0; m < 4; ++m) if (m != j) l *= (s - sn[m]) / (sn[j] - sn[m]); r += l * yv[j]; }
    return r;
  }
};

class Solver {
 public:
  n909::Net& net; Params P; int n = 0, nnode = 0;
  std::vector<double> x; double t = 0;
  std::function<double(double)> nextBreak = [](double) { return 1e30; };   // next time (> t) a step has to end at
  std::function<void(const Solver&, const StepRec&)> onStep;
  StepRec rec, prev;
  explicit Solver(n909::Net& nn) : net(nn) {}

  struct RecSet { std::vector<n909::Net::Rec> dio, bjt, op, inv, cmp, ota; };
  RecSet recs[4];   // device records of stage 1, 2, 3 (index 0..2) and of everything else (3): bypass replays the stamp of the device at the voltages of its own last evaluation
  void swapRecs(int k) { RecSet& r = recs[k]; std::swap(net.recDio, r.dio); std::swap(net.recBjt, r.bjt); std::swap(net.recOp, r.op); std::swap(net.recInv, r.inv); std::swap(net.recCmp, r.cmp); std::swap(net.recOta, r.ota); }
  // ---- pattern, evaluations ----
  std::vector<int> pi, pj, pidx; std::vector<double> Gv, Cv, A1v, A2v;
  std::vector<double> fn, Qn;   // f and Q at x_n
  std::vector<double> sc, sc2;
  bool haveJac = false; double jacT = 0;
  void init(const std::vector<double>& x0, double t0)
  {
    net.tanOn = true; net.bypassTol = 0.0; net.prestamp = false; net.partialLU = false; net.dcMode = false; net.trapFrom = 1e30;
    n = net.nUnk; nnode = net.nNodes - 1; x = x0; t = t0; fn.assign(n, 0); Qn.assign(n, 0); sc.assign(n, 1); sc2.assign(n, 1); haveJac = false; prev.valid = false; rec.valid = false;
  }
  bool patGrew = false;   // the pattern changed after the Jacobian of the step was formed
  void pattern()
  {
    if (!pi.empty() && (size_t)net.touchedList.size() == pi.size()) return;
    const size_t oldPat = pi.size();
    std::vector<int> l = net.touchedList; std::sort(l.begin(), l.end()); pi.clear(); pj.clear(); pidx.clear();
    for (int idx : l) { pidx.push_back(idx); pi.push_back(idx / n); pj.push_back(idx % n); }
    if (oldPat != 0 && pi.size() != oldPat) patGrew = true;   // a device touched new matrix entries: G, C of the step are of the old pattern
  }
  void setEvalState(double dtv)
  {
    net.stepIndex = 0; net.dt = dtv; net.hPrev = 0.0; net.trapStep = false; net.dcMode = false; net.bypassTol = P.bypass; net.linAValid = false; net.luValid = false;
    if ((int)net.q1.size() != net.nq) net.q1.assign(net.nq, 0.0); std::fill(net.q1.begin(), net.q1.end(), 0.0); if ((int)net.q2.size() != net.nq) net.q2.assign(net.nq, 0.0); std::fill(net.q2.begin(), net.q2.end(), 0.0);
  }
  // r = A x - B at X (dt = 1): F = f, Q = charge rows
  void evalStage(const double* X, double tt, double* F, double* Q, int recSel = 3)
  {
    net.x.assign(X, X + n); setEvalState(1.0); if (P.bypass > 0.0) swapRecs(recSel);
    net.assemble(tt);
    if (P.bypass > 0.0) swapRecs(recSel); pattern();
    std::fill(F, F + n, 0.0); for (size_t k = 0; k < pi.size(); ++k) F[pi[k]] += net.A[(size_t)pidx[k]] * X[pj[k]];
    for (int i = 0; i < n; ++i) F[i] -= net.B[i];
    std::fill(Q, Q + n, 0.0); const int ns = net.nq; for (int s = 0; s < ns; ++s) { const int a = net.slotA[s], b = net.slotB[s]; const double q = net.qNow[s]; if (a > 0) Q[a - 1] += q; if (b > 0) Q[b - 1] -= q; }
    for (int i = 0; i < n; ++i) F[i] -= Q[i];
  }
  // f, Q, G, C at (xs, tt)
  void jac(const std::vector<double>& xs, double tt)
  {
    net.x = xs; setEvalState(1.0); if (P.bypass > 0.0) swapRecs(2); net.assemble(tt); pattern();
    A1v.resize(pi.size()); A2v.resize(pi.size()); for (size_t k = 0; k < pi.size(); ++k) A1v[k] = net.A[(size_t)pidx[k]];
    std::fill(fn.begin(), fn.end(), 0.0); for (size_t k = 0; k < pi.size(); ++k) fn[pi[k]] += A1v[k] * xs[pj[k]];
    for (int i = 0; i < n; ++i) fn[i] -= net.B[i];
    std::fill(Qn.begin(), Qn.end(), 0.0); for (int s = 0; s < net.nq; ++s) { const int a = net.slotA[s], b = net.slotB[s]; const double q = net.qNow[s]; if (a > 0) Qn[a - 1] += q; if (b > 0) Qn[b - 1] -= q; }
    for (int i = 0; i < n; ++i) fn[i] -= Qn[i];
    setEvalState(2.0); net.assemble(tt); if (P.bypass > 0.0) swapRecs(2); for (size_t k = 0; k < pi.size(); ++k) A2v[k] = net.A[(size_t)pidx[k]];
    Gv.resize(pi.size()); Cv.resize(pi.size()); for (size_t k = 0; k < pi.size(); ++k) { Cv[k] = 2.0 * (A1v[k] - A2v[k]); Gv[k] = A1v[k] - Cv[k]; }
    haveJac = true; jacT = tt; patGrew = false;
  }
  void matvecC(const std::vector<double>& v, std::vector<double>& out) const { std::fill(out.begin(), out.end(), 0.0); for (size_t k = 0; k < pi.size(); ++k) out[pi[k]] += Cv[k] * v[pj[k]]; }

  // ---- factorisations of the step ----
  CLU clu; std::vector<cd> Mc;
  bool ensureStruct()
  {
    if (net.patDirty || !net.sp.ok || net.sp.n != n) { if (net.anDirty || net.sp.n != n) { net.spAnalyze(); net.anDirty = false; } net.patDirty = false; if (!net.spPivot()) return false; }
    return true;
  }
  bool factor(double h)
  {
    if (Gv.size() != pi.size() || Cv.size() != pi.size() || patGrew) { haveJac = false; jacT = -1e30; return false; }   // pattern grew since the Jacobian: renew it
    // real: lam1 / h C + G in net.A
    const double l1 = radau5::kLam[0].real() / h;
    for (int idx : net.touchedList) net.A[(size_t)idx] = 0.0;
    for (size_t k = 0; k < pi.size(); ++k) net.A[(size_t)pidx[k]] = Gv[k] + l1 * Cv[k];
    if (!ensureStruct()) return false;
    if (!net.spRefactor()) { if (!net.spPivot() || !net.spRefactor()) return false; }
    // complex: lam2 / h C + G
    if (Mc.size() != (size_t)n * n) Mc.assign((size_t)n * n, cd(0)); const cd l2 = radau5::kLam[1] / h;
    for (size_t k = 0; k < pi.size(); ++k) Mc[(size_t)pidx[k]] = cd(Gv[k]) + l2 * Cv[k];
    return clu.refactor(net.sp, Mc);
  }

  // ---- one step attempt from (t, x) with step h; returns 0 accepted, 1 error rejected (hNew set), 2 Newton failed (hNew set) ----
  std::vector<double> X[3], F[3], Qr[3], R[3], dX[3], rt1, w1, tmpv, F2, Cf2, cont, errv; std::vector<cd> rt2, w2;
  int lastNit = 0; double theta = 1.0, faccon = 1.0, hNew = 0.0; bool firstStep = true, lastReject = false;
  int attempt(double h)
  {
    const int nn = n;
    for (int j = 0; j < 3; ++j) { X[j].resize(nn); F[j].resize(nn); Qr[j].resize(nn); R[j].resize(nn); dX[j].resize(nn); }
    rt1.resize(nn); w1.resize(nn); rt2.resize(nn); w2.resize(nn); tmpv.resize(nn); F2.resize(nn); Cf2.resize(nn); cont.resize(nn); errv.resize(nn);
    for (int i = 0; i < nn; ++i) { const double a = i < nnode ? P.atolV : P.atolI; sc[i] = a + P.rtol * std::fabs(x[i]); }
    // start values of the stages: extrapolation of the polynomial of the step before, else x_n
    for (int j = 0; j < 3; ++j) {
      const bool poly = prev.valid && !lastReject;
      if (poly) { const double s = (t + radau5::kC[j] * h - prev.t) / prev.h; for (int i = 0; i < nn; ++i) X[j][i] = prev.eval(i, s); }
      else for (int i = 0; i < nn; ++i) X[j][i] = x[i];
    }
    if (!factor(h)) { hNew = 0.5 * h; return 2; }
    double dynold = 1.0, thq = 1.0, thqold = 1.0; theta = 1.0; faccon = 1.0; int nit = 0; bool conv = false;   // no carry-over of the convergence rate of the step before: after the first iteration only an increment below fnewt counts as converged
    for (int m = 0; m < P.nitMax; ++m) {
      ++nit;
      for (int j = 0; j < 3; ++j) evalStage(X[j].data(), t + radau5::kC[j] * h, F[j].data(), Qr[j].data(), j);
      if (patGrew) { haveJac = false; jacT = -1e30; hNew = h; return 2; }   // new matrix entries during the iteration: G, C are of the old pattern, redo the step with a new Jacobian
      for (int i = 0; i < 3; ++i) for (int r = 0; r < nn; ++r) { double s = 0.0; for (int k = 0; k < 3; ++k) s += radau5::kAi[i][k] * (Qr[k][r] - Qn[r]); R[i][r] = s + h * F[i][r]; }
      for (int r = 0; r < nn; ++r) { double a = 0.0; cd b(0); for (int i = 0; i < 3; ++i) { a += radau5::kVi[0][i].real() * R[i][r]; b += radau5::kVi[1][i] * R[i][r]; } rt1[r] = -a / h; rt2[r] = -b / h; }
      net.spSolve(rt1, w1); clu.solve(net.sp, rt2, w2);
      for (int i = 0; i < 3; ++i) for (int r = 0; r < nn; ++r) dX[i][r] = radau5::kV[i][0].real() * w1[r] + 2.0 * (radau5::kV[i][1] * w2[r]).real();
      double dyno = 0.0; for (int i = 0; i < 3; ++i) for (int r = 0; r < nn; ++r) { const double q = dX[i][r] / sc[r]; dyno += q * q; } dyno = std::sqrt(dyno / (3.0 * nn));
      double dmax = 0.0; for (int i = 0; i < 3; ++i) for (int r = 0; r < nn; ++r) dmax = std::max(dmax, std::fabs(dX[i][r]) / sc[r]);
      if (!std::isfinite(dyno)) { hNew = 0.5 * h; return 2; }
      if (m > 0) {
        thq = dyno / dynold; theta = (m == 1) ? thq : std::sqrt(thq * thqold); thqold = thq;
        if (theta < 0.99) { faccon = theta / (1.0 - theta); const double dyth = faccon * dyno * std::pow(theta, P.nitMax - 1 - m) / P.fnewt;
          if (dyth >= 1.0) { const double qn = std::max(1e-4, std::min(20.0, dyth)); hNew = 0.8 * std::pow(qn, -1.0 / (4.0 + P.nitMax - 1 - m)) * h; return 2; } }
        else { hNew = 0.5 * h; return 2; }
      }
      dynold = std::max(dyno, 1e-16);
      for (int i = 0; i < 3; ++i) for (int r = 0; r < nn; ++r) X[i][r] += dX[i][r];
      if (faccon * dyno <= P.fnewt && dmax <= P.dmaxConv) { conv = true; break; }
    }
    lastNit = nit;
    if (!conv) { hNew = 0.5 * h; return 2; }
    // error estimate
    for (int r = 0; r < nn; ++r) { F2[r] = (radau5::kDD[0] * (X[0][r] - x[r]) + radau5::kDD[1] * (X[1][r] - x[r]) + radau5::kDD[2] * (X[2][r] - x[r])) / h; }
    if (patGrew) { haveJac = false; jacT = -1e30; hNew = h; return 2; }
    matvecC(F2, Cf2);
    auto solveErr = [&](const std::vector<double>& c) { net.spSolve(c, errv); };
    for (int r = 0; r < nn; ++r) cont[r] = Cf2[r] - fn[r];
    solveErr(cont);
    for (int i = 0; i < nn; ++i) { const double a = i < nnode ? P.atolV : P.atolI; sc2[i] = a + P.rtol * std::max(std::fabs(x[i]), std::fabs(X[2][i])); }
    auto errNorm = [&]() { double e = 0.0; for (int r = 0; r < nn; ++r) { const double q = errv[r] / sc2[r]; e += q * q; } return std::max(std::sqrt(e / nn), 1e-10); };
    double err = errNorm();
    if (err >= 1.0 && (firstStep || lastReject)) {   // second estimate after a failed first one (stiff correction of Radau5)
      std::vector<double> xe(nn), Fe(nn), Qe(nn); for (int r = 0; r < nn; ++r) xe[r] = x[r] + errv[r];
      evalStage(xe.data(), t, Fe.data(), Qe.data()); for (int r = 0; r < nn; ++r) cont[r] = Cf2[r] - Fe[r];
      solveErr(cont); err = errNorm();
    }
    const double fac = std::min(P.safe, P.safe * (1 + 2 * P.nitMax) / (nit + 2 * P.nitMax));
    const double quot = std::max(P.facr, std::min(P.facl, std::pow(err, 0.25) / fac)); hNew = h / quot;
    return err >= 1.0 ? 1 : 0;
  }

  // ---- integration to tEnd ----
  std::function<double(double)> hCap; bool stop = false; double hCarry = 0.0;   // hCap: soft upper limit of the step at t; stop: set by onStep, run() returns after that step; hCarry: step size kept between calls
  bool run(double tEnd)
  {
    double h = hCarry > 0.0 ? hCarry : P.h0; bool needJac = true; const double eps = 1e-10; long attempts = 0;
    while (t < tEnd - eps) {
      double hStep = std::min(h, P.hMax); if (hCap) hStep = std::min(hStep, std::max(hCap(t), P.hMin * 4)); hStep = std::min(hStep, tEnd - t); const double tb = nextBreak(t); bool atBreak = false;
      if (tb < 1e29 && t + hStep >= tb - 1e-13) { hStep = tb - t; atBreak = true; }
      if (t + 1.0001 * hStep >= tEnd - eps) hStep = tEnd - t;   // avoid a tiny last step
      if (hStep <= P.hMin * 1.0001) return false;
      if (needJac || !haveJac) { if (!haveJac || needJac) jac(x, t); needJac = false; }
      else { std::vector<double> Fx(n), Qx(n); evalStage(x.data(), t, Fx.data(), Qx.data(), 2); fn = Fx; Qn = Qx; }
      if (++attempts > P.maxAttempts) return false;
      const int rc = attempt(hStep);
      if (rc == 2) { lastReject = true; h = std::max(hNew, P.hMin); needJac = !(jacT == t); continue; }
      if (rc == 1) { lastReject = true; h = hNew; continue; }
      // accepted
      rec.t = t; rec.h = hStep; rec.x0 = x; for (int j = 0; j < 3; ++j) rec.X[j] = X[j]; rec.valid = true;
      if (onStep) onStep(*this, rec);
      prev = rec; t += hStep; x = X[2]; firstStep = false; lastReject = false;
      if (atBreak) prev.valid = false;
      h = hNew;
      if (atBreak) h = std::min(h, P.h0);
      if (hNew > hStep && hNew < 1.2 * hStep && theta < P.thet) h = hStep;
      needJac = !(theta < P.thet && lastNit <= 2);   // Radau5: recompute the Jacobian unless the convergence was fast
      if (atBreak) needJac = true;
      if (stop) { stop = false; hCarry = std::max(h, 0.1 * P.h0); return true; }
    }
    hCarry = std::max(h, 0.1 * P.h0); return true;
  }
};
}
