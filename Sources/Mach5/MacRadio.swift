import CoreLocation
import CoreWLAN
import Mach5Core

/// This Mac's Wi-Fi for the Antenna. macOS only tells the names of networks to programs that may know where
/// the Mac is, so it asks the user for that, the first time X51 looks for networks.
final class MacRadio: NSObject, WirelessRadio, CWEventDelegate, CLLocationManagerDelegate {
    private let interface: CWInterface, location = CLLocationManager()
    private let queue = DispatchQueue(label: "Mach5 Wi-Fi", qos: .userInitiated)
    private let lock = NSLock()
    private var current = WirelessState()       // under the lock, like the next two
    private var orderCount = 0, unfinishedCount = 0
    private var known: [[UInt8]: CWNetwork] = [:]     // on the queue

    /// Nil on a Mac without Wi-Fi. On the main thread.
    override init() { fatalError("use find()") }
    private init(interface: CWInterface) { self.interface = interface; super.init() }
    static func find() -> MacRadio? {
        guard let interface = CWWiFiClient.shared().interface() else { return nil }
        let radio = MacRadio(interface: interface)
        radio.location.delegate = radio
        CWWiFiClient.shared().delegate = radio
        for event in [CWEventType.ssidDidChange, .linkDidChange, .powerDidChange] { try? CWWiFiClient.shared().startMonitoringEvent(with: event) }
        radio.refresh()
        return radio
    }

    var state: WirelessState { lock.withLock { current } }

    // MARK: What macOS tells

    private var isPermitted: Bool { [.authorizedAlways, .authorized].contains(location.authorizationStatus) }
    private var joinedName: [UInt8]? { interface.ssidData().map { [UInt8]($0) } }

    private func refresh() {
        queue.async { [self] in
            let name = joinedName
            lock.withLock { current.joined = name }
        }
    }
    func ssidDidChangeForWiFiInterface(withName interfaceName: String) { refresh() }
    func linkDidChangeForWiFiInterface(withName interfaceName: String) { refresh() }
    func powerStateDidChangeForWiFiInterface(withName interfaceName: String) { refresh() }
    func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) { refresh() }

    // MARK: What it is told

    /// One after another. What becomes of an order nobody waits for any more is not told.
    private func order(joining: [UInt8]? = nil, _ work: @escaping (_ finish: (WirelessState.Trouble) -> Void) -> Void) {
        let number = lock.withLock {
            orderCount += 1
            unfinishedCount += 1
            current.isBusy = true
            current.trouble = .none
            current.joining = joining
            return orderCount
        }
        queue.async { [self] in
            work { trouble in
                let name = joinedName
                lock.withLock {
                    unfinishedCount -= 1
                    current.isBusy = unfinishedCount > 0
                    current.joined = name
                    if number == orderCount { current.trouble = trouble; current.joining = nil }
                }
            }
        }
    }

    /// Whether the names of networks may be known, for which the user is asked if they were not yet.
    private func hasPermission() -> Bool {
        if location.authorizationStatus == .notDetermined {
            DispatchQueue.main.async { self.location.requestWhenInUseAuthorization() }
            for _ in 0..<250 where location.authorizationStatus == .notDetermined { usleep(100_000) }
        }
        return isPermitted
    }

    private func findNetworks(_ name: [UInt8]? = nil) throws {
        var strongest: [[UInt8]: CWNetwork] = [:]
        for network in try interface.scanForNetworks(withSSID: name.map { Data($0) }) {
            guard let data = network.ssidData, !data.isEmpty, !data.contains(0) else { continue }     // hidden ones have no name
            let bytes = [UInt8](data)
            if network.rssiValue > strongest[bytes]?.rssiValue ?? Int.min { strongest[bytes] = network }
        }
        if let name { known[name] = strongest[name]; return }
        known = strongest
        let found = strongest.map { name, network in
            WirelessState.Network(name: name, signal: network.rssiValue, channel: network.wlanChannel?.channelNumber ?? 0, isSecret: !network.supportsSecurity(.none) && !network.supportsSecurity(.OWE))
        }.sorted { $0.signal > $1.signal }
        lock.withLock { current.found = found }
    }

    func look() {
        order { [self] finish in
            guard interface.powerOn() else { finish(.switchedOff); return }
            guard hasPermission() else { finish(.notPermitted); return }
            do { try findNetworks(); finish(.none) } catch { finish(Self.trouble(error)) }
        }
    }

    func join(_ name: [UInt8], password: String) {
        order(joining: name) { [self] finish in
            guard interface.powerOn() else { finish(.switchedOff); return }
            guard hasPermission() else { finish(.notPermitted); return }
            let before = joinedName
            if before == name { finish(.none); return }
            do {
                if known[name] == nil { try findNetworks(name) }
                guard let network = known[name] else { finish(.notFound); return }
                try interface.associate(to: network, password: password.isEmpty ? nil : password)
                finish(.none)
            } catch {
                finish(Self.trouble(error))
                if before != nil { returnToKnownNetwork() }
            }
        }
    }

    func leave() { order { [self] finish in interface.disassociate(); finish(.none) } }

    /// A network that could not be joined must not leave the Mac without one: macOS goes back by itself to
    /// those it knows, at the latest when its Wi-Fi is switched on again.
    private func returnToKnownNetwork() {
        for attempt in 0..<2 {
            for _ in 0..<16 { if joinedName != nil { refresh(); return }; usleep(500_000) }
            if attempt == 0 { try? interface.setPower(false); usleep(500_000); try? interface.setPower(true) }
        }
        refresh()
    }

    private static func trouble(_ error: Error) -> WirelessState.Trouble {
        let error = error as NSError
        FileHandle.standardError.write(Data("Wi-Fi: \(error.domain) \(error.code): \(error.localizedDescription)\n".utf8))
        guard error.domain == CWErrorDomain, let code = CWErr(rawValue: error.code) else { return .device }
        switch code {
        case .cweapolErr, .cwChallengeFailureErr, .cwInvalidPMKErr, .cwSupplicantTimeoutErr, .cwInvalidFormatErr: return .accessDenied
        case .cwTimeoutErr: return .timedOut
        case .cwOperationNotPermittedErr: return .notPermitted
        case .cwNotSupportedErr, .cwUnsupportedCapabilitiesErr: return .notSupported
        case .cwAssociationDeniedErr, .cwReassociationDeniedErr: return .refused
        default: return .device
        }
    }
}
