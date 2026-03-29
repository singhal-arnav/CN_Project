/*
 * Implementation of D2TCP (Deadline-Aware Datacenter TCP) based on:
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
     * \param tcb           internal congestion state
     * \param bytesInFlight bytes currently in flight (unused by D2TCP but kept for interface compatibility)
     */
    uint32_t GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight) override;

    /**
     * \brief Set the absolute deadline for this flow.
     * \param deadline  Absolute simulation time by which the flow must finish.
     */
    void SetDeadline(Time deadline);

    /**
     * \brief Set the flow start time (used to compute the total deadline interval).
     * \param startTime  Absolute simulation time at which the flow started.
     */
    void SetFlowStartTime(Time startTime);

    /**
     * \brief TracedCallback signature for D2TCP penalty updates.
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
     * \return gamma in (GAMMA_MIN, 1]
     */
    double ComputeGamma() const;

    /**
     * \brief Compute the D2TCP penalty \f$d\f$.
     * \param alpha  DCTCP congestion estimate in [0, 1]
     * \param gamma  Deadline-urgency factor in (0, 1]
     */
    static double ComputePenalty(double alpha, double gamma);

    // Internal state

    Time m_deadline;      //!< Absolute deadline; Time::Max() means "no deadline"
    Time m_flowStartTime; //!< Absolute simulation time when the flow started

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
