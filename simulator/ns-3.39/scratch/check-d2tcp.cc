#include "ns3/core-module.h"
#include "ns3/internet-module.h"

using namespace ns3;

int main (int argc, char *argv[])
{
  // 1. Create a factory and set the TypeId by name
  ObjectFactory factory;
  factory.SetTypeId ("ns3::TcpD2tcp");

  // 2. Try to create the object
  // If the TypeId isn't registered, this is where it will fail/crash
  Ptr<TcpCongestionOps> algo = factory.Create<TcpCongestionOps> ();
  
  if (algo) {
    NS_LOG_UNCOND ("Success: D2TCP is registered and accessible!");
  } else {
    NS_LOG_UNCOND ("Error: D2TCP failed to instantiate.");
  }

  return 0;
}
