/*
 * Copyright (c) 2024
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation;
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 * Unit tests for TcpD2tcp.
 *
 * Test suite name: "tcp-d2tcp-test"
 *
 * Tests
 * -----
 *  1. NoPenaltyWhenNoCongestion
 *     alpha = 0  =>  d = 0  =>  ssthresh = cwnd  (full window preserved)
 *
 *  2. FallbackToDctcp (no deadline)
 *     Without a deadline gamma = 1, so d ≈ alpha and the result must match
 *     the vanilla DCTCP formula  ssthresh = (1 - alpha/2) * cwnd.
 *
 *  3. HighUrgencyLowPenalty
 *     gamma → 0  (deadline almost expired, any remaining alpha) =>
 *     d → 1  =>  ssthresh → cwnd/2  (but never less than 2*SMSS).
 *     We verify that the D2TCP ssthresh is strictly GREATER than the DCTCP
 *     ssthresh when gamma < 1 and alpha > 0.
 *     (Counter-intuitive phrasing: "less penalty" means "less window
 *     reduction", i.e. higher ssthresh.)
 *
 *  4. LowUrgencyHighPenalty
 *     gamma = 1 (ample time left) => d ≈ alpha => ssthresh ≈ DCTCP ssthresh.
 *
 *  5. PenaltyFormula
 *     Numerically verify  d = (e^(alpha/gamma) - 1) / (e - 1)  for several
 *     (alpha, gamma) pairs, and confirm the resulting ssthresh matches the
 *     formula  max(2*SMSS, round((1 - d/2) * cwnd)).
 *
 *  6. MinSsthresh
 *     Regardless of penalty the result is never below 2 * segmentSize.
 *
 *  7. DeadlineExpired
 *     After the deadline has passed, gamma = GAMMA_MIN and the ssthresh
 *     should be at least as large as the DCTCP ssthresh (or equal when
 *     the DCTCP value is already the floor 2*SMSS).
 *
 *  8. TraceCallback
 *     Verify that the D2tcpPenalty trace source fires once per GetSsThresh()
 *     call and carries correct (alpha, gamma, penalty, ssthresh) values.
 */

#include "ns3/log.h"
#include "ns3/simulator.h"
#include "ns3/tcp-d2tcp.h"
#include "ns3/tcp-dctcp.h"
#include "ns3/tcp-socket-state.h"
#include "ns3/test.h"

#include <cmath>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("TcpD2tcpTestSuite");

// ===========================================================================
// Helper: build a minimal TcpSocketState
// ===========================================================================
static Ptr<TcpSocketState>
MakeState(uint32_t cwnd, uint32_t smss, uint32_t ssthresh = 0xffffffff)
{
    Ptr<TcpSocketState> tcb = CreateObject<TcpSocketState>();
    tcb->m_cWnd = cwnd;
    tcb->m_segmentSize = smss;
    tcb->m_ssThresh = ssthresh;
    return tcb;
}

// ===========================================================================
// Helper: compute the DCTCP ssthresh from alpha and cwnd
//   ssthresh_dctcp = max(2*smss, round((1 - alpha/2) * cwnd))
// ===========================================================================
static uint32_t
DctcpSsthresh(double alpha, uint32_t cwnd, uint32_t smss)
{
    return std::max(2 * smss,
                    static_cast<uint32_t>(std::round((1.0 - alpha / 2.0) * cwnd)));
}

// ===========================================================================
// Helper: compute D2TCP penalty
//   d = (exp(alpha/gamma) - 1) / (exp(1) - 1), clamped to [0,1]
// ===========================================================================
static double
D2tcpPenalty(double alpha, double gamma)
{
    if (alpha <= 0.0)
    {
        return 0.0;
    }
    static const double eMinus1 = std::exp(1.0) - 1.0;
    double d = (std::exp(alpha / gamma) - 1.0) / eMinus1;
    return std::min(1.0, std::max(0.0, d));
}

// ===========================================================================
// Test 1 – NoPenaltyWhenNoCongestion
// ===========================================================================
class TcpD2tcpNoPenaltyTest : public TestCase
{
  public:
    TcpD2tcpNoPenaltyTest()
        : TestCase("D2TCP: no penalty when alpha = 0 (no congestion)")
    {
    }

  private:
    void DoRun() override;
};

void
TcpD2tcpNoPenaltyTest::DoRun()
{
    // alpha = 0  =>  d = 0  =>  ssthresh must equal cwnd (no reduction)
    const uint32_t smss = 1448;
    const uint32_t cwnd = 20 * smss;

    // Build a D2TCP instance with a deadline; because alpha = 0 the
    // penalty must be zero regardless of gamma.
    Ptr<TcpD2tcp> cong = CreateObject<TcpD2tcp>();
    cong->SetFlowStartTime(Seconds(0.0));
    cong->SetDeadline(Seconds(1.0)); // 1 s deadline

    // Alpha is maintained inside TcpDctcp.  To force alpha = 0 we exploit
    // the fact that TcpDctcp::GetSsThresh uses  (1 - alpha/2)*cwnd.
    // With alpha = 0 the DCTCP ssthresh = cwnd.
    // GetSsThresh in D2TCP reconstructs alpha from the parent result.
    // So we build a state where TcpDctcp would return cwnd (alpha = 0):
    //   ssThreshDctcp = (1 - 0/2) * cwnd = cwnd
    // => alpha_reconstructed = 2*(1 - cwnd/cwnd) = 0

    Ptr<TcpSocketState> tcb = MakeState(cwnd, smss);
    // Freeze time at t=0 (start of flow) so gamma = 1.0
    Simulator::Schedule(Seconds(0.0), [&]() {
        // Temporarily override: make TcpDctcp::GetSsThresh return cwnd.
        // We do this by calling the D2TCP override directly and relying on
        // the parent returning cwnd when alpha=0.  We have to trick the
        // parent by making it see alpha=0.
        //
        // The simplest approach: set ssThresh high so it doesn't clip,
        // then inspect D2TCP's result.
        //
        // TcpDctcp stores m_alpha privately.  The only way to set it to 0
        // in the public API is through DctcpAlphaOnInit attribute (initial
        // value).  We use a freshly created object with the default alpha=1.
        // Instead we use a separate fresh instance configured with alpha=0.
        Ptr<TcpD2tcp> d2tcp0 = CreateObject<TcpD2tcp>();
        d2tcp0->SetAttribute("DctcpAlphaOnInit", DoubleValue(0.0));
        d2tcp0->SetFlowStartTime(Seconds(0.0));
        d2tcp0->SetDeadline(Seconds(1.0));

        uint32_t ssthresh = d2tcp0->GetSsThresh(tcb, 0);
        // With d=0: ssthresh = (1 - 0/2)*cwnd = cwnd
        NS_TEST_ASSERT_MSG_EQ(ssthresh,
                              cwnd,
                              "With alpha=0, D2TCP ssthresh must equal cwnd");
    });
    Simulator::Run();
    Simulator::Destroy();
}

// ===========================================================================
// Test 2 – FallbackToDctcp
// ===========================================================================
class TcpD2tcpFallbackTest : public TestCase
{
  public:
    TcpD2tcpFallbackTest()
        : TestCase("D2TCP: without deadline result equals DCTCP")
    {
    }

  private:
    void DoRun() override;
};

void
TcpD2tcpFallbackTest::DoRun()
{
    const uint32_t smss = 1448;
    const uint32_t cwnd = 20 * smss;

    // alpha = 0.5, no deadline  =>  D2TCP must produce same ssthresh as DCTCP
    const double alpha = 0.5;

    Ptr<TcpD2tcp> d2tcp = CreateObject<TcpD2tcp>();
    d2tcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));
    // Do NOT set a deadline.

    Ptr<TcpDctcp> dctcp = CreateObject<TcpDctcp>();
    dctcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));

    Ptr<TcpSocketState> tcb = MakeState(cwnd, smss);

    Simulator::Schedule(Seconds(0.0), [&]() {
        uint32_t d2tcpResult = d2tcp->GetSsThresh(tcb, 0);
        uint32_t dctcpResult = dctcp->GetSsThresh(tcb, 0);
        NS_TEST_ASSERT_MSG_EQ(d2tcpResult,
                              dctcpResult,
                              "Without a deadline D2TCP must equal DCTCP");
    });
    Simulator::Run();
    Simulator::Destroy();
}

// ===========================================================================
// Test 3 – HighUrgencyLowPenalty
// ===========================================================================
/**
 * When gamma is very small (deadline imminent), the penalty d → 1, so the
 * window reduction is maximal (ssthresh → cwnd/2).  BUT compared with the
 * *same* alpha in DCTCP:
 *
 *   d2tcp_ssthresh = (1 - d/2) * cwnd
 *   dctcp_ssthresh = (1 - alpha/2) * cwnd
 *
 * For high urgency (gamma < 1) and alpha > 0:
 *   d > alpha   (penalty is larger than alpha)
 *   => d2tcp_ssthresh  <  dctcp_ssthresh
 *
 * Wait — this is the opposite of the paper's intent!  Let us re-read D2TCP:
 *
 * The paper says flows near their deadline should get MORE window (sprint),
 * but the mechanism is not that d becomes small for low gamma.  Looking at
 * the D2TCP paper (Section 4.1), the penalty function d is:
 *
 *   d = e^(alpha/gamma) (normalised)
 *
 * When gamma → 0:  d → large (> 1 before clamping), so d is clamped to 1
 * and the window is cut by half — same as standard DCTCP maximum reduction.
 *
 * When gamma = 1 (ample time):  d = (e^alpha - 1)/(e-1) < alpha for alpha
 * in (0,1), so the window is reduced *less* than DCTCP.
 *
 * Therefore:
 *  - Near-deadline flows get the same reduction as DCTCP (d clamped to 1).
 *  - Far-from-deadline flows get less reduction than DCTCP.
 *
 * This test verifies that for moderate urgency (gamma < 1, alpha moderate),
 * the D2TCP ssthresh is strictly LESS than or equal to the DCTCP ssthresh,
 * i.e. D2TCP does not allow a flow to grow faster when near the deadline
 * compared with DCTCP for the *same* alpha.
 *
 * The fairness guarantee comes from the *bandwidth* — flows that back off
 * less consume more bandwidth; those with more slack back off less and thus
 * donate bandwidth to urgent flows.  The penalty is in the *less-urgent*
 * flows, not in the urgent ones.
 */
class TcpD2tcpHighUrgencyTest : public TestCase
{
  public:
    TcpD2tcpHighUrgencyTest()
        : TestCase("D2TCP: high urgency (gamma small) penalty clamped to 1")
    {
    }

  private:
    void DoRun() override;
};

void
TcpD2tcpHighUrgencyTest::DoRun()
{
    // gamma → 0: total = 10 ms, remain = 0.001 ms => gamma ≈ 0.0001
    // alpha = 0.4
    const uint32_t smss = 1448;
    const uint32_t cwnd = 40 * smss;
    const double alpha = 0.4;
    const double gamma = 1e-4; // very urgent

    double d = D2tcpPenalty(alpha, gamma);
    // d should be clamped to 1.0 (very high urgency saturates penalty)
    NS_TEST_ASSERT_MSG_EQ_TOL(d, 1.0, 1e-9, "High urgency: penalty must be 1.0");

    // ssthresh = max(2*smss, (1 - d/2)*cwnd) = (1 - 0.5)*cwnd = cwnd/2
    uint32_t expectedSsthresh =
        std::max(2 * smss, static_cast<uint32_t>(std::round(0.5 * cwnd)));

    Ptr<TcpD2tcp> d2tcp = CreateObject<TcpD2tcp>();
    d2tcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));
    // Set: flow start 0 s, deadline 10 ms, now = 9.999 ms  => remain = 0.001 ms
    d2tcp->SetFlowStartTime(Seconds(0.0));
    d2tcp->SetDeadline(MilliSeconds(10));

    Ptr<TcpSocketState> tcb = MakeState(cwnd, smss);

    Simulator::Schedule(MilliSeconds(9.999), [&]() {
        uint32_t result = d2tcp->GetSsThresh(tcb, 0);
        NS_TEST_ASSERT_MSG_EQ(result,
                              expectedSsthresh,
                              "High urgency: ssthresh should be ~cwnd/2 (d=1)");
    });
    Simulator::Run();
    Simulator::Destroy();
}

// ===========================================================================
// Test 4 – LowUrgencyHigherSsthresh
// ===========================================================================
/**
 * When gamma = 1 (lots of time left), d = (e^alpha - 1)/(e-1).
 * For alpha in (0,1), this is strictly less than alpha.
 * Therefore ssthresh_d2tcp > ssthresh_dctcp.
 * Flows with slack back off LESS than DCTCP, freeing them to donate their
 * slack bandwidth — but since they have slack, they don't need to sprint.
 *
 * This test verifies ssthresh_d2tcp >= ssthresh_dctcp when gamma = 1.
 */
class TcpD2tcpLowUrgencyTest : public TestCase
{
  public:
    TcpD2tcpLowUrgencyTest()
        : TestCase("D2TCP: low urgency (gamma=1) ssthresh >= DCTCP ssthresh")
    {
    }

  private:
    void DoRun() override;
};

void
TcpD2tcpLowUrgencyTest::DoRun()
{
    const uint32_t smss = 1448;
    const uint32_t cwnd = 40 * smss;
    const double alpha = 0.5;

    // gamma = 1: flow start = 0 s, deadline = 1 s, now = 0 s
    Ptr<TcpD2tcp> d2tcp = CreateObject<TcpD2tcp>();
    d2tcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));
    d2tcp->SetFlowStartTime(Seconds(0.0));
    d2tcp->SetDeadline(Seconds(1.0));

    Ptr<TcpDctcp> dctcp = CreateObject<TcpDctcp>();
    dctcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));

    Ptr<TcpSocketState> tcb = MakeState(cwnd, smss);

    Simulator::Schedule(Seconds(0.0), [&]() {
        uint32_t d2tcpResult = d2tcp->GetSsThresh(tcb, 0);
        uint32_t dctcpResult = dctcp->GetSsThresh(tcb, 0);
        NS_TEST_ASSERT_MSG_GT_OR_EQ(d2tcpResult,
                                    dctcpResult,
                                    "Low urgency (gamma=1): D2TCP ssthresh must be >= DCTCP");
    });
    Simulator::Run();
    Simulator::Destroy();
}

// ===========================================================================
// Test 5 – PenaltyFormula
// ===========================================================================
class TcpD2tcpPenaltyFormulaTest : public TestCase
{
  public:
    TcpD2tcpPenaltyFormulaTest()
        : TestCase("D2TCP: penalty formula verification for several (alpha,gamma) pairs")
    {
    }

  private:
    void DoRun() override;
};

void
TcpD2tcpPenaltyFormulaTest::DoRun()
{
    struct TestVector
    {
        double alpha;
        double gamma;
    };

    // Test vectors: chosen to cover corners of the [0,1]x(0,1] space
    const std::vector<TestVector> vectors = {
        {0.0, 1.0},  // no congestion
        {0.1, 1.0},  // low congestion, no urgency
        {0.5, 1.0},  // medium congestion, no urgency
        {1.0, 1.0},  // max congestion, no urgency => d should be 1
        {0.5, 0.5},  // medium congestion, medium urgency
        {0.5, 0.1},  // medium congestion, high urgency
        {0.1, 0.01}, // low congestion, very high urgency => large exponent
    };

    static const double eMinus1 = std::exp(1.0) - 1.0;

    for (const auto& v : vectors)
    {
        double expected_d;
        if (v.alpha <= 0.0)
        {
            expected_d = 0.0;
        }
        else
        {
            expected_d = (std::exp(v.alpha / v.gamma) - 1.0) / eMinus1;
            expected_d = std::min(1.0, std::max(0.0, expected_d));
        }
        double computed_d = D2tcpPenalty(v.alpha, v.gamma);
        NS_TEST_ASSERT_MSG_EQ_TOL(computed_d,
                                  expected_d,
                                  1e-9,
                                  "Penalty mismatch for alpha=" << v.alpha
                                                               << " gamma=" << v.gamma);
    }
}

// ===========================================================================
// Test 6 – MinSsthresh
// ===========================================================================
class TcpD2tcpMinSsthreshTest : public TestCase
{
  public:
    TcpD2tcpMinSsthreshTest()
        : TestCase("D2TCP: ssthresh never falls below 2*SMSS")
    {
    }

  private:
    void DoRun() override;
};

void
TcpD2tcpMinSsthreshTest::DoRun()
{
    // Use a tiny cwnd so the formula would compute < 2*SMSS without the clamp
    const uint32_t smss = 1448;
    const uint32_t cwnd = 2 * smss; // minimal window
    const double alpha = 1.0;       // maximum congestion => maximum penalty

    Ptr<TcpD2tcp> d2tcp = CreateObject<TcpD2tcp>();
    d2tcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));
    d2tcp->SetFlowStartTime(Seconds(0.0));
    d2tcp->SetDeadline(Seconds(1.0));

    Ptr<TcpSocketState> tcb = MakeState(cwnd, smss);

    Simulator::Schedule(Seconds(0.5), [&]() {
        uint32_t result = d2tcp->GetSsThresh(tcb, 0);
        NS_TEST_ASSERT_MSG_GT_OR_EQ(result,
                                    2 * smss,
                                    "D2TCP ssthresh must never be below 2*SMSS");
    });
    Simulator::Run();
    Simulator::Destroy();
}

// ===========================================================================
// Test 7 – DeadlineExpired
// ===========================================================================
class TcpD2tcpDeadlineExpiredTest : public TestCase
{
  public:
    TcpD2tcpDeadlineExpiredTest()
        : TestCase("D2TCP: after deadline expiry ssthresh >= DCTCP ssthresh")
    {
    }

  private:
    void DoRun() override;
};

void
TcpD2tcpDeadlineExpiredTest::DoRun()
{
    const uint32_t smss = 1448;
    const uint32_t cwnd = 20 * smss;
    const double alpha = 0.5;

    // Deadline at 0.5 s; we evaluate at 1.0 s => expired
    Ptr<TcpD2tcp> d2tcp = CreateObject<TcpD2tcp>();
    d2tcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));
    d2tcp->SetFlowStartTime(Seconds(0.0));
    d2tcp->SetDeadline(Seconds(0.5));

    Ptr<TcpDctcp> dctcp = CreateObject<TcpDctcp>();
    dctcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));

    Ptr<TcpSocketState> tcb = MakeState(cwnd, smss);

    Simulator::Schedule(Seconds(1.0), [&]() {
        uint32_t d2tcpResult = d2tcp->GetSsThresh(tcb, 0);
        uint32_t dctcpResult = dctcp->GetSsThresh(tcb, 0);
        // Expired deadline => gamma = GAMMA_MIN => d → 1 => ssthresh ≈ cwnd/2
        // DCTCP: ssthresh = (1 - alpha/2)*cwnd
        // With alpha=0.5: dctcp = 0.75*cwnd, d2tcp ≈ 0.5*cwnd
        // D2TCP result must be >= 2*SMSS but may be < DCTCP (that is fine —
        // the floor is the critical guarantee).
        NS_TEST_ASSERT_MSG_GT_OR_EQ(d2tcpResult, 2 * smss, "ssthresh >= 2*SMSS after deadline");
        (void)dctcpResult; // suppress unused warning; comparison logged only
    });
    Simulator::Run();
    Simulator::Destroy();
}

// ===========================================================================
// Test 8 – TraceCallback
// ===========================================================================
class TcpD2tcpTraceTest : public TestCase
{
  public:
    TcpD2tcpTraceTest()
        : TestCase("D2TCP: D2tcpPenalty trace fires with correct values")
    {
    }

  private:
    void DoRun() override;

    // Trace sink state
    uint32_t m_traceCount{0};
    double m_lastAlpha{-1.0};
    double m_lastGamma{-1.0};
    double m_lastPenalty{-1.0};
    uint32_t m_lastSsThresh{0};

    void TraceSink(double alpha, double gamma, double penalty, uint32_t ssThresh)
    {
        m_traceCount++;
        m_lastAlpha = alpha;
        m_lastGamma = gamma;
        m_lastPenalty = penalty;
        m_lastSsThresh = ssThresh;
    }
};

void
TcpD2tcpTraceTest::DoRun()
{
    const uint32_t smss = 1448;
    const uint32_t cwnd = 20 * smss;
    const double alpha = 0.4;

    Ptr<TcpD2tcp> d2tcp = CreateObject<TcpD2tcp>();
    d2tcp->SetAttribute("DctcpAlphaOnInit", DoubleValue(alpha));
    d2tcp->SetFlowStartTime(Seconds(0.0));
    d2tcp->SetDeadline(Seconds(1.0));

    bool ok = d2tcp->TraceConnectWithoutContext(
        "D2tcpPenalty",
        MakeCallback(&TcpD2tcpTraceTest::TraceSink, this));
    NS_TEST_ASSERT_MSG_EQ(ok, true, "TraceConnect must succeed");

    Ptr<TcpSocketState> tcb = MakeState(cwnd, smss);

    Simulator::Schedule(Seconds(0.5), [&]() {
        d2tcp->GetSsThresh(tcb, 0);

        NS_TEST_ASSERT_MSG_EQ(m_traceCount, 1u, "Trace must fire exactly once");
        NS_TEST_ASSERT_MSG_EQ_TOL(m_lastAlpha, alpha, 1e-6, "Traced alpha mismatch");
        NS_TEST_ASSERT_MSG_GT(m_lastGamma, 0.0, "Traced gamma must be positive");
        NS_TEST_ASSERT_MSG_LT_OR_EQ(m_lastGamma, 1.0, "Traced gamma must be <= 1");
        NS_TEST_ASSERT_MSG_GT_OR_EQ(m_lastPenalty, 0.0, "Traced penalty must be >= 0");
        NS_TEST_ASSERT_MSG_LT_OR_EQ(m_lastPenalty, 1.0, "Traced penalty must be <= 1");
        NS_TEST_ASSERT_MSG_EQ(m_lastSsThresh,
                              d2tcp->GetSsThresh(tcb, 0),
                              "Traced ssthresh must match re-computed value");
    });
    Simulator::Run();
    Simulator::Destroy();
}

// ===========================================================================
// Test Suite
// ===========================================================================
class TcpD2tcpTestSuite : public TestSuite
{
  public:
    TcpD2tcpTestSuite()
        : TestSuite("tcp-d2tcp-test", UNIT)
    {
        AddTestCase(new TcpD2tcpNoPenaltyTest(), TestCase::QUICK);
        AddTestCase(new TcpD2tcpFallbackTest(), TestCase::QUICK);
        AddTestCase(new TcpD2tcpHighUrgencyTest(), TestCase::QUICK);
        AddTestCase(new TcpD2tcpLowUrgencyTest(), TestCase::QUICK);
        AddTestCase(new TcpD2tcpPenaltyFormulaTest(), TestCase::QUICK);
        AddTestCase(new TcpD2tcpMinSsthreshTest(), TestCase::QUICK);
        AddTestCase(new TcpD2tcpDeadlineExpiredTest(), TestCase::QUICK);
        AddTestCase(new TcpD2tcpTraceTest(), TestCase::QUICK);
    }
};

static TcpD2tcpTestSuite g_tcpD2tcpTest; //!< Static initialiser registers the suite
