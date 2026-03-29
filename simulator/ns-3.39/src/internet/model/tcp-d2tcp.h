/*
 * Implementation of D2TCP (Deadline-Driven Datacenter TCP) based on:
 *   Balajee Vamanan, Jahangir Hasan, T. N. Vijaykumar.
 *   "Deadline-Aware Datacenter TCP (D2TCP)."
 *   ACM SIGCOMM Computer Communication Review, Vol. 42, No. 4, 2012.
 *   https://doi.org/10.1145/2377677.2377709
 */

#ifndef TCP_D2TCP_H
#define TCP_D2TCP_H

#include "tcp-dctcp.h"

#include "ns3/nstime.h"
#include "ns3/traced-callback.h"

namespace ns3
{

/**
 * \ingroup tcp
 * \brief An implementation of D2TCP (Deadline-Driven Datacenter TCP).
 */

class TcpD2tcp : public TcpDctcp
{
  public:
    /**
     * \brief Get the type ID.
     * \return the object TypeId
     */
    static TypeId GetTypeId();

    /** \brief Default constructor. */
    TcpD2tcp();

    /**
     * \brief Copy constructor.
     * \param sock the object to copy
     */
    TcpD2tcp(const TcpD2tcp& sock);

    /** \brief Destructor. */
    ~TcpD2tcp() override;

    // Documented in base class
    std::string GetName() const override;
    Ptr<TcpCongestionOps> Fork() override;

    /**
     * \brief Compute new ssthresh using D2TCP's deadline-aware penalty.
     *
     * Overrides TcpDctcp::GetSsThresh() to scale the DCTCP alpha by the
     * urgency factor \f$\gamma\f$ before computing the window reduction.
     *
     * \param tcb           internal congestion state
     * \param bytesInFlight bytes currently in flight (unused by D2TCP but
     *                      kept for interface compatibility)
     * \return new slow-start threshold in bytes
     */
    uint32_t GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight) override;

    /**
     * \brief Set the absolute deadline for this flow.
     *
     * Call this before the connection is established so that the urgency
     * factor is available from the first congestion event.
     *
     * \param deadline  Absolute simulation time by which the flow must finish.
     */
    void SetDeadline(Time deadline);

    /**
     * \brief Set the flow start time (used to compute the total deadline interval).
     *
     * If not called explicitly the first invocation of GetSsThresh() will
     * record the current simulator time as the flow-start time.
     *
     * \param startTime  Absolute simulation time at which the flow started.
     */
    void SetFlowStartTime(Time startTime);

    /**
     * \brief TracedCallback signature for D2TCP penalty updates.
     *
     * Fired every time GetSsThresh() is called and a deadline is active.
     *
     * \param [in] alpha     Current DCTCP congestion estimate
     * \param [in] gamma     Deadline-urgency factor (remaining / total)
     * \param [in] penalty   Computed penalty value \f$d\f$
     * \param [in] ssThresh  Resulting slow-start threshold (bytes)
     */
    typedef void (*PenaltyTracedCallback)(double alpha,
                                          double gamma,
                                          double penalty,
                                          uint32_t ssThresh);

  protected:
    /**
     * \brief Compute the deadline-urgency factor \f$\gamma\f$.
     *
     * Returns 1.0 when no deadline has been configured (DCTCP fallback).
     * Otherwise returns \f$t_{\text{remain}} / t_{\text{total}}\f$ clamped
     * to (GAMMA_MIN, 1].
     *
     * \return gamma in (GAMMA_MIN, 1]
     */
    double ComputeGamma() const;

    /**
     * \brief Compute the D2TCP penalty \f$d\f$.
     *
     * \f$d = \alpha^{\gamma}\f$, clamped to [0, 1].
     *
     * \param alpha  DCTCP congestion estimate in [0, 1]
     * \param gamma  Deadline-urgency factor in (0, 1]
     * \return penalty d in [0, 1]
     */
    static double ComputePenalty(double alpha, double gamma);

    // Internal state

    Time m_deadline;      //!< Absolute deadline; Time::Max() means "no deadline"
    Time m_flowStartTime; //!< Absolute simulation time when the flow started
    bool m_startTimeSet;  //!< True once m_flowStartTime has been initialised
    bool m_deadlineSet;   //!< True when a real deadline has been configured

    /** \brief Minimum value for gamma to prevent division-by-zero. */
    static constexpr double GAMMA_MIN = 1e-9;

    /**
     * \brief Traced callback fired on every ssthresh update.
     *        Signature: (alpha, gamma, penalty, ssThresh)
     */
    TracedCallback<double, double, double, uint32_t> m_tracePenalty;
};

} // namespace ns3

#endif /* TCP_D2TCP_H */
