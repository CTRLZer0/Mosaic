// Mosaic — on-device RSD loopback packet tunnel.
// SPDX-License-Identifier: AGPL-3.0-only
import NetworkExtension

final class PacketTunnelProvider: NEPacketTunnelProvider {
    private let interfaceAddress = "10.7.1.1"
    private let peerAddress = "10.7.0.1"

    override func startTunnel(
        options: [String: NSObject]?,
        completionHandler: @escaping (Error?) -> Void
    ) {
        let ipv4 = NEIPv4Settings(
            addresses: [interfaceAddress],
            subnetMasks: ["255.255.255.255"]
        )
        ipv4.includedRoutes = [
            NEIPv4Route(destinationAddress: peerAddress, subnetMask: "255.255.255.255")
        ]
        ipv4.excludedRoutes = [.default()]

        let settings = NEPacketTunnelNetworkSettings(tunnelRemoteAddress: peerAddress)
        settings.ipv4Settings = ipv4
        setTunnelNetworkSettings(settings) { [weak self] error in
            guard error == nil else {
                completionHandler(error)
                return
            }
            self?.pumpPackets()
            completionHandler(nil)
        }
    }

    override func stopTunnel(
        with reason: NEProviderStopReason,
        completionHandler: @escaping () -> Void
    ) {
        completionHandler()
    }

    private func pumpPackets() {
        packetFlow.readPackets { [weak self] packets, protocols in
            guard let self else { return }
            var reflected = packets
            for index in reflected.indices
            where protocols[index].int32Value == AF_INET && reflected[index].count >= 20 {
                reflected[index].withUnsafeMutableBytes { raw in
                    guard let bytes = raw.baseAddress?.assumingMemoryBound(to: UInt8.self) else {
                        return
                    }
                    for offset in 0..<4 {
                        let temporary = bytes[12 + offset]
                        bytes[12 + offset] = bytes[16 + offset]
                        bytes[16 + offset] = temporary
                    }
                }
            }
            self.packetFlow.writePackets(reflected, withProtocols: protocols)
            self.pumpPackets()
        }
    }
}
