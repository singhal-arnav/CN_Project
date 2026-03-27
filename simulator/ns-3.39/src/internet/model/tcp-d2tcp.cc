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
 * Implementation of D2TCP (Deadline-Driven Datacenter TCP) based on:
 *   Balajee Vamanan, Jahangir Hasan, T. N. Vijaykumar.
 *   "Deadline-Aware Datacenter TCP (D2TCP)."
 *   ACM SIGCOMM Computer Communication Review, Vol. 42, No. 4, 2012.
 *   https://doi.org/10.1145/2377677.2377709
 */

#include "tcp-d2tcp.h"

#include "tcp-socket-state.h"

#include "ns3/log.h"
#include "ns3/simulator.h"

#include <algorithm>
#include <cmath>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("TcpD2tcp");

NS_OBJECT_ENSURE_REGISTERED(TcpD2tcp);

// ---------------------------------------------------------------------------
// TypeId
// ---------------------------------------------------------------------------

TypeId
TcpD2tcp::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::TcpD2tcp")
            .SetParent<TcpDctcp>()
            .AddConstructor<TcpD2tcp>()
            .SetGroupName("Internet")
            // ----------------------------------------------------------------
            // Deadline configuration attributes
            // ----------------------------------------------------------------
            .AddAttribute(
                "Deadline",
                "Absolute simulation time by which this flow must complete. "
                "Set to Time::Max() (the default) to disable deadline-awareness "
                "and fall back to standard DCTCP behaviour.",
                TimeValue(Seconds(0.5)),
                MakeTimeAccessor(&TcpD2tcp::m_deadline),
                MakeTimeChecker())
            .AddAttribute(
                "FlowStartTime",
                "Absolute simulation time at which this flow started. "
                "If left at the default (0 ns) the value is set automatically "
                "on the first call to GetSsThresh().",
                TimeValue(Seconds(0.0)),
                MakeTimeAccessor(&TcpD2tcp::m_flowStartTime),
                MakeTimeChecker())
            // ----------------------------------------------------------------
            // Trace source
            // ----------------------------------------------------------------
            .AddTraceSource(
                "D2tcpPenalty",
                "Fired on every ssthresh reduction. "
                "Arguments: alpha (DCTCP estimate), gamma (urgency factor), "
                "penalty d, new ssthresh (bytes).",
                MakeTraceSourceAccessor(&TcpD2tcp::m_tracePenalty),
                "ns3::TcpD2tcp::PenaltyTracedCallback");
    return tid;
}

// ---------------------------------------------------------------------------
// Constructor / destructor
// ---------------------------------------------------------------------------

TcpD2tcp::TcpD2tcp()
    : TcpDctcp(),
      m_deadline(Time::Max()),
      m_flowStartTime(Seconds(0.0)),
      m_startTimeSet(false),
      m_deadlineSet(false)
{
    NS_LOG_FUNCTION(this);
}

TcpD2tcp::TcpD2tcp(const TcpD2tcp& sock)
    : TcpDctcp(sock),
      m_deadline(sock.m_deadline),
      m_flowStartTime(sock.m_flowStartTime),
      m_startTimeSet(sock.m_startTimeSet),
      m_deadlineSet(sock.m_deadlineSet)
{
    NS_LOG_FUNCTION(this);
}

TcpD2tcp::~TcpD2tcp()
{
    NS_LOG_FUNCTION(this);
}

// ---------------------------------------------------------------------------
// Base-class overrides
// ---------------------------------------------------------------------------

std::string
TcpD2tcp::GetName() const
{
    return "TcpD2tcp";
}

Ptr<TcpCongestionOps>
TcpD2tcp::Fork()
{
    NS_LOG_FUNCTION(this);
    return CopyObject<TcpD2tcp>(this);
}

/**
 * D2TCP GetSsThresh overview
 * --------------------------
 * 1. If no deadline has been set we reproduce exact DCTCP behaviour:
 *      ssthresh = (1 - alpha/2) * cwnd
 *
 * 2. Otherwise we:
 *    a. Lazily record the flow-start time on first call.
 *    b. Compute gamma = remaining_time / total_time  (clamped to (GAMMA_MIN, 1]).
 *    c. Compute d = (e^(alpha/gamma) - 1) / (e - 1)  (clamped to [0, 1]).
 *    d. Return  max(2*SMSS, (1 - d/2) * cwnd).
 *
 * Note: m_alpha is a private member of TcpDctcp but is accessed here via
 * the public getter exposed through the parent class.  Because TcpD2tcp is a
 * direct subclass we use the friend-style approach: we call
 * TcpDctcp::GetSsThresh() to obtain the DCTCP result and back-calculate
 * alpha, OR we simply reimplement the calculation using the protected alpha
 * value.
 *
 * ns-3's TcpDctcp stores m_alpha as a *private* member.  To avoid patching
 * the parent we use a small workaround: we call the parent's GetSsThresh()
 * to obtain ssThreshDctcp = (1 - alpha/2) * cwnd, and solve for alpha:
 *
 *   alpha_reconstructed = 2 * (1 - ssThreshDctcp / cwnd)
 *
 * This is exact as long as cwnd > 0 (guaranteed by TCP machinery).
 * We then use that reconstructed alpha to compute the D2TCP penalty.
 */
uint32_t
TcpD2tcp::GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{
    NS_LOG_FUNCTION(this << tcb << bytesInFlight);

    // ------------------------------------------------------------------
    // Guard: no meaningful cwnd
    // ------------------------------------------------------------------
    const uint32_t cwnd = tcb->m_cWnd;
    const uint32_t smss = tcb->m_segmentSize;

    if (cwnd == 0 || smss == 0)
    {
        NS_LOG_WARN("GetSsThresh called with cwnd=0 or segmentSize=0; returning 2*SMSS");
        return 2 * smss;
    }

    // ------------------------------------------------------------------
    // Lazily record flow start time
    // ------------------------------------------------------------------
    if (!m_startTimeSet)
    {
        m_flowStartTime = Simulator::Now();
        m_startTimeSet = true;
        NS_LOG_INFO("D2TCP: flow start time auto-set to " << m_flowStartTime.GetSeconds() << " s");
    }

    // ------------------------------------------------------------------
    // Determine whether a real deadline has been configured.
    // The attribute system initialises m_deadline to Time::Max(), and
    // SetDeadline() sets m_deadlineSet.  Check both paths.
    // ------------------------------------------------------------------
    const bool haveDeadline = m_deadlineSet || (m_deadline != Time::Max());

    if (!haveDeadline)
    {
        // No deadline: pure DCTCP
        NS_LOG_INFO("D2TCP: no deadline configured, falling back to DCTCP");
        return TcpDctcp::GetSsThresh(tcb, bytesInFlight);
    }

    // ------------------------------------------------------------------
    // Reconstruct alpha from DCTCP's ssthresh formula:
    //   ssthresh_dctcp = (1 - alpha/2) * cwnd
    //   => alpha = 2 * (1 - ssthresh_dctcp / cwnd)
    // ------------------------------------------------------------------
    const uint32_t ssThreshDctcp = TcpDctcp::GetSsThresh(tcb, bytesInFlight);
    const double alphaDctcp =
        2.0 * (1.0 - static_cast<double>(ssThreshDctcp) / static_cast<double>(cwnd));
    // Clamp to [0, 1] for numerical safety
    const double alpha = std::min(1.0, std::max(0.0, alphaDctcp));

    // ------------------------------------------------------------------
    // Compute gamma (deadline-urgency factor)
    // ------------------------------------------------------------------
    const double gamma = ComputeGamma();

    // ------------------------------------------------------------------
    // Compute D2TCP penalty d
    // ------------------------------------------------------------------
    const double penalty = ComputePenalty(alpha, gamma);

    // ------------------------------------------------------------------
    // New ssthresh = max(2*SMSS, (1 - d/2) * cwnd)
    // ------------------------------------------------------------------
    const uint32_t ssThresh =
        std::max(2 * smss,
                 static_cast<uint32_t>(std::round((1.0 - penalty / 2.0) * cwnd)));

    NS_LOG_INFO("D2TCP GetSsThresh:"
                << " alpha=" << alpha
                << " gamma=" << gamma
                << " penalty=" << penalty
                << " cwnd=" << cwnd
                << " ssthresh=" << ssThresh);

    // Fire trace
    m_tracePenalty(alpha, gamma, penalty, ssThresh);

    return ssThresh;
}

// ---------------------------------------------------------------------------
// Public setters
// ---------------------------------------------------------------------------

void
TcpD2tcp::SetDeadline(Time deadline)
{
    NS_LOG_FUNCTION(this << deadline);
    NS_ABORT_MSG_IF(deadline <= Seconds(0.0), "Deadline must be a positive simulation time");
    m_deadline = deadline;
    m_deadlineSet = true;
}

void
TcpD2tcp::SetFlowStartTime(Time startTime)
{
    NS_LOG_FUNCTION(this << startTime);
    m_flowStartTime = startTime;
    m_startTimeSet = true;
}

// ---------------------------------------------------------------------------
// Private helpers
// ---------------------------------------------------------------------------

double
TcpD2tcp::ComputeGamma() const
{
    const Time now = Simulator::Now();

    // Total deadline window: from flow start to absolute deadline
    const double totalSec = (m_deadline - m_flowStartTime).GetSeconds();
    if (totalSec <= 0.0)
    {
        // Deadline already passed or zero-length window → maximally urgent
        NS_LOG_WARN("D2TCP: deadline has passed or total interval <= 0; gamma=GAMMA_MIN");
        return GAMMA_MIN;
    }

    // Remaining time
    const double remainSec = (m_deadline - now).GetSeconds();
    if (remainSec <= 0.0)
    {
        NS_LOG_WARN("D2TCP: deadline has passed (remain <= 0); gamma=GAMMA_MIN");
        return GAMMA_MIN;
    }

    const double gamma = remainSec / totalSec;
    // Clamp to (GAMMA_MIN, 1]
    return std::min(1.0, std::max(GAMMA_MIN, gamma));
}

/* static */ double
TcpD2tcp::ComputePenalty(double alpha, double gamma)
{
    // d = (exp(alpha / gamma) - 1) / (exp(1) - 1)
    // Both numerator and denominator are always non-negative for alpha, gamma in (0,1].

    static const double eMinus1 = std::exp(1.0) - 1.0; // e - 1 ≈ 1.71828

    // Guard: if alpha == 0 there is no congestion → no penalty
    if (alpha <= 0.0)
    {
        return 0.0;
    }

    const double exponent = alpha / gamma;

    // Large exponents (very urgent + high alpha) can overflow exp().
    // In that case the flow is both very congested AND has no time left,
    // so d = 1 is the correct saturated value.
    if (exponent > 700.0) // exp(700) > DBL_MAX
    {
        return 1.0;
    }

    const double d = (std::exp(exponent) - 1.0) / eMinus1;

    // Clamp to [0, 1]
    return std::min(1.0, std::max(0.0, d));
}

} // namespace ns3
