#ifndef TCP_SDND2TCP_MOD_H
#define TCP_SDND2TCP_MOD_H

#include "tcp-d2tcp.h"

namespace ns3 {

class TcpSdnD2tcpMod : public TcpD2tcp
{
public:
  static TypeId GetTypeId (void);
  TcpSdnD2tcpMod (void);
  TcpSdnD2tcpMod (const TcpSdnD2tcpMod& sock);
  virtual ~TcpSdnD2tcpMod (void);

  virtual std::string GetName () const;
  virtual Ptr<TcpCongestionOps> Fork ();

  // Overriding to implement p = alpha^(d + r) [cite: 32, 195]
  virtual uint32_t GetSsThresh (Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight);

  // New SDN penalty logic 
  static double ComputePenalty (double alpha, double gamma, double r);

protected:
  double m_r; // The NEW priority factor [cite: 194]
  
  double m_predictedAlpha; //!< EWMA of the congestion factor alpha
  const double m_beta = 0.25; //!< Prediction smoothing factor (0 < beta < 1)
};

} // namespace ns3
#endif
