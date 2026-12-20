"""Create the gateway fallback header and SD override without starting a listener."""
from argparse import ArgumentParser
import server
parser=ArgumentParser(description=__doc__)
parser.add_argument("--ip", help="Your laptop's current Wi-Fi IPv4 address")
if __name__=="__main__":
    ip=parser.parse_args().ip or server.lan_ip()
    if not server.is_lan(ip):
        parser.error("Expected a private IPv4 address.")
    server.configure(server.BASE,ip,8000,server.get_key(server.BASE/"data"))
    print("Open",server.BASE/"GatewayPacket"/"GatewayPacket.ino")
