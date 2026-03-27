#ifndef TCP_DEADLINE_TAG_H
#define TCP_DEADLINE_TAG_H

#include "ns3/tag.h"
#include "ns3/nstime.h"
#include "ns3/packet.h"

namespace ns3 {

class TcpDeadlineTag : public Tag
{
public:
  TcpDeadlineTag () : m_sendTime (Seconds (0)), m_deadline (Seconds (0)) {}
  TcpDeadlineTag (Time sendTime, Time deadline) : m_sendTime(sendTime), m_deadline(deadline) {}

  static TypeId GetTypeId (void)
  {
    static TypeId tid = TypeId ("ns3::TcpDeadlineTag")
      .SetParent<Tag> ()
      .AddConstructor<TcpDeadlineTag> ();
    return tid;
  }

  virtual TypeId GetInstanceTypeId (void) const override
  {
    return GetTypeId ();
  }

  virtual uint32_t GetSerializedSize () const override
  {
    return 16; // 2 x 8-byte doubles
  }

  virtual void Serialize (TagBuffer i) const override
  {
    i.WriteDouble (m_sendTime.GetSeconds ());
    i.WriteDouble (m_deadline.GetSeconds ());
  }

  virtual void Deserialize (TagBuffer i) override
  {
    m_sendTime = Seconds (i.ReadDouble ());
    m_deadline = Seconds (i.ReadDouble ());
  }

  virtual void Print (std::ostream &os) const override
  {
    os << "sendTime=" << m_sendTime.GetSeconds () << " deadline=" << m_deadline.GetSeconds ();
  }

  Time GetSendTime () const { return m_sendTime; }
  Time GetDeadline () const { return m_deadline; }

private:
  Time m_sendTime;
  Time m_deadline;
};

} // namespace ns3

#endif // TCP_DEADLINE_TAG_H

