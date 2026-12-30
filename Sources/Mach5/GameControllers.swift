import CoreHaptics
import Foundation
import GameController
import IOKit.hid
import Mach5Core
import Pads

/// The Mac's game controllers for X51. macOS knows the pads of the large makers and looks after them itself; levers, spinners and
/// boards for arcade cabinets are read as they come over USB, by the same code as on a Raspberry Pi (X51/Controllers/Pads.c); and
/// each mouse or trackball is told apart from the others, as a game may want one of them.
final class GameControllers {
    /// It has to stay: macOS calls it whenever something is plugged in or pressed.
    nonisolated(unsafe) static var current: GameControllers?

    private let input: TouchInput, motors = Motors()
    private var places: [ObjectIdentifier: Int] = [:]
    private var others: [IOHIDDevice: Other] = [:]
    private let manager = IOHIDManagerCreate(kCFAllocatorDefault, IOOptionBits(kIOHIDOptionsTypeNone))

    /// On the main thread, where all of it is said.
    init(_ input: TouchInput) {
        self.input = input
        let center = NotificationCenter.default
        func watch(_ name: Notification.Name, _ body: @escaping (Any) -> Void) { center.addObserver(forName: name, object: nil, queue: .main) { if let object = $0.object { body(object) } } }
        watch(.GCControllerDidConnect) { [weak self] in if let one = $0 as? GCController { self?.add(one) } }
        watch(.GCControllerDidDisconnect) { [weak self] in self?.remove($0 as AnyObject) }
        watch(.GCMouseDidConnect) { [weak self] in if let one = $0 as? GCMouse { self?.add(one) } }
        watch(.GCMouseDidDisconnect) { [weak self] in self?.remove($0 as AnyObject) }
        input.onRumble = { [motors] place, low, high, seconds in motors.run(place, low, high, seconds) }
        GCController.controllers().forEach(add)
        GCMouse.mice().forEach(add)
        watchOthers()
    }

    private func remove(_ object: AnyObject) { if let place = places.removeValue(forKey: ObjectIdentifier(object)) { input.removeController(place); motors.set(place, nil) } }

    // MARK: Those macOS knows

    private static let buttons: [(String, X51ControllerButton)] = [
        (GCInputButtonA, X51ButtonSouth), (GCInputButtonB, X51ButtonEast), (GCInputButtonX, X51ButtonWest), (GCInputButtonY, X51ButtonNorth),
        (GCInputLeftShoulder, X51ButtonLeftShoulder), (GCInputRightShoulder, X51ButtonRightShoulder), (GCInputLeftTrigger, X51ButtonLeftTrigger), (GCInputRightTrigger, X51ButtonRightTrigger),
        (GCInputButtonOptions, X51ButtonSelect), (GCInputButtonMenu, X51ButtonStart), (GCInputLeftThumbstickButton, X51ButtonLeftStick), (GCInputRightThumbstickButton, X51ButtonRightStick),
        (GCInputButtonHome, X51ButtonGuide), (GCInputDualShockTouchpadButton, X51ButtonTouch)
    ]

    private func add(_ controller: GCController) {
        guard places[ObjectIdentifier(controller)] == nil else { return }
        let profile = controller.physicalInputProfile, isPad = profile.dpads[GCInputRightThumbstick] != nil
        guard let place = input.addController(isPad ? X51ControllerPad : X51ControllerStick, name: controller.vendorName ?? controller.productCategory) else { return }
        places[ObjectIdentifier(controller)] = place
        motors.set(place, controller.haptics)
        // The guide button is macOS's own, unless a game says it wants it.
        profile.buttons[GCInputButtonHome]?.preferredSystemGestureState = .disabled
        profile.valueDidChangeHandler = { [input] profile, _ in input.changeController(place) { Self.read(profile, into: &$0) } }
        input.changeController(place) { Self.read(profile, into: &$0) }
    }

    private static func read(_ profile: GCPhysicalInputProfile, into state: inout X51Controller) {
        var held: UInt32 = 0
        for (name, button) in buttons where profile.buttons[name]?.isPressed == true { held |= 1 << button.rawValue }
        // An arcade stick's buttons are named by row and column: the lower row begins with the ones used most.
        for row in 0..<2 { for column in 0..<4 {
            guard profile.buttons[GCButtonElementName.arcadeButton(row: row, column: column).rawValue]?.isPressed == true else { continue }
            held |= 1 << [[X51ButtonWest, X51ButtonNorth, X51ButtonRightShoulder, X51ButtonLeftShoulder], [X51ButtonSouth, X51ButtonEast, X51ButtonRightTrigger, X51ButtonLeftTrigger]][row][column].rawValue
        } }
        if let pad = profile.dpads[GCInputDirectionPad] {
            for (one, button) in [(pad.up, X51ButtonUp), (pad.down, X51ButtonDown), (pad.left, X51ButtonLeft), (pad.right, X51ButtonRight)] where one.isPressed { held |= 1 << button.rawValue }
        }
        func whole(_ value: Float?) -> Int32 { Int32(max(-1, min(1, value ?? 0)) * 32767) }
        let left = profile.dpads[GCInputLeftThumbstick], right = profile.dpads[GCInputRightThumbstick]
        state.axes = (whole(left?.xAxis.value), -whole(left?.yAxis.value), whole(right?.xAxis.value), -whole(right?.yAxis.value), whole(profile.buttons[GCInputLeftTrigger]?.value), whole(profile.buttons[GCInputRightTrigger]?.value))
        state.buttons = held
    }

    /// The motors of those macOS knows, on a queue of their own: to start one takes a while, for which nobody waits.
    private final class Motors {
        private final class Motor { let engine: CHHapticEngine; var player: CHHapticPatternPlayer?; init(_ engine: CHHapticEngine) { self.engine = engine } }
        private let queue = DispatchQueue(label: "ai.agentiloop.mach5.motors")
        private var haptics: [Int: GCDeviceHaptics] = [:], motors: [Int: [GCHapticsLocality: Motor]] = [:]

        func set(_ place: Int, _ one: GCDeviceHaptics?) { queue.async { [self] in motors[place] = nil; haptics[place] = one } }
        func run(_ place: Int, _ low: Float, _ high: Float, _ seconds: Double) {
            queue.async { [self] in
                guard let one = haptics[place] else { return }
                let handles: [(GCHapticsLocality, Float)] = one.supportedLocalities.isSuperset(of: [.leftHandle, .rightHandle]) ? [(.leftHandle, low), (.rightHandle, high)] : [(.default, max(low, high))]
                for (part, strength) in handles { do { try run(place, one, part, strength, seconds) } catch { motors[place]?[part] = nil } }      // the next time with a new engine
            }
        }
        private func run(_ place: Int, _ one: GCDeviceHaptics, _ part: GCHapticsLocality, _ strength: Float, _ seconds: Double) throws {
            let known = motors[place]?[part]
            try known?.player?.stop(atTime: CHHapticTimeImmediate)
            known?.player = nil
            guard strength > 0, seconds > 0, let motor = known ?? one.createEngine(withLocality: part).map(Motor.init) else { return }
            if known == nil {
                motor.engine.stoppedHandler = { [weak self] _ in self?.queue.async { self?.motors[place]?[part] = nil } }
                motor.engine.resetHandler = { [weak self] in self?.queue.async { self?.motors[place]?[part] = nil } }
                try motor.engine.start()
                motors[place, default: [:]][part] = motor
            }
            let event = CHHapticEvent(eventType: .hapticContinuous, parameters: [CHHapticEventParameter(parameterID: .hapticIntensity, value: strength), CHHapticEventParameter(parameterID: .hapticSharpness, value: 0.5)], relativeTime: 0, duration: seconds)
            motor.player = try motor.engine.makePlayer(with: CHHapticPattern(events: [event], parameters: []))
            try motor.player?.start(atTime: CHHapticTimeImmediate)
        }
    }

    /// It says how far it was moved, not where the pointer is, so it goes on where that is at the edge.
    private func add(_ mouse: GCMouse) {
        guard places[ObjectIdentifier(mouse)] == nil, let own = mouse.mouseInput, let place = input.addController(X51ControllerPointer, name: mouse.vendorName ?? "Mouse") else { return }
        places[ObjectIdentifier(mouse)] = place
        var restX: Float = 0, restY: Float = 0
        own.mouseMovedHandler = { [input] _, x, y in
            restX += x; restY -= y          // up is more there
            let wholeX = restX.rounded(.towardZero), wholeY = restY.rounded(.towardZero)
            restX -= wholeX; restY -= wholeY
            input.changeController(place) { $0.turned.0 &+= Int32(wholeX); $0.turned.1 &+= Int32(wholeY) }
        }
        let buttons = [own.leftButton, own.rightButton, own.middleButton].compactMap { $0 } + (own.auxiliaryButtons ?? [])
        for (number, button) in buttons.prefix(32).enumerated() {
            button.pressedChangedHandler = { [input] _, _, isDown in input.changeController(place) { if isDown { $0.buttons |= 1 << UInt32(number) } else { $0.buttons &= ~(1 << UInt32(number)) } } }
        }
    }

    // MARK: The others

    /// One plug, behind which there may be several.
    private final class Other {
        let input: TouchInput, buffer = UnsafeMutablePointer<UInt8>.allocate(capacity: 1024), set = UnsafeMutablePointer<PadSet>.allocate(capacity: 1)
        var places: [Int?] = []
        init(_ input: TouchInput) { self.input = input; set.initialize(to: PadSet()) }
        deinit { buffer.deallocate(); set.deallocate() }
        func take(_ report: UnsafePointer<UInt8>, _ count: Int) {
            var answer = [UInt8](repeating: 0, count: Int(PAD_LONGEST_MESSAGE))
            _ = takePadReport(set, report, UInt32(count), &answer)
            let states = withUnsafeBytes(of: &set.pointee.states) { Array($0.bindMemory(to: X51Controller.self)) }
            for (index, place) in places.enumerated() { if let place { input.changeController(place) { $0.buttons = states[index].buttons; $0.axes = states[index].axes; $0.turned = states[index].turned } } }
        }
    }

    private func watchOthers() {
        // Only these: for a keyboard macOS would ask its user first.
        let wanted = [kHIDUsage_GD_Joystick, kHIDUsage_GD_GamePad, kHIDUsage_GD_MultiAxisController].map { [kIOHIDDeviceUsagePageKey: kHIDPage_GenericDesktop, kIOHIDDeviceUsageKey: $0] }
        IOHIDManagerSetDeviceMatchingMultiple(manager, wanted as CFArray)
        let own = Unmanaged.passUnretained(self).toOpaque()
        IOHIDManagerRegisterDeviceMatchingCallback(manager, { context, _, _, device in Unmanaged<GameControllers>.fromOpaque(context!).takeUnretainedValue().add(device) }, own)
        IOHIDManagerRegisterDeviceRemovalCallback(manager, { context, _, _, device in Unmanaged<GameControllers>.fromOpaque(context!).takeUnretainedValue().remove(device) }, own)
        IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetMain(), CFRunLoopMode.commonModes.rawValue)
        IOHIDManagerOpen(manager, IOOptionBits(kIOHIDOptionsTypeNone))
    }

    private func add(_ device: IOHIDDevice) {
        guard others[device] == nil, !GCController.supportsHIDDevice(device), let description = IOHIDDeviceGetProperty(device, kIOHIDReportDescriptorKey as CFString) as? Data else { return }
        func number(_ key: String) -> UInt32 { (IOHIDDeviceGetProperty(device, key as CFString) as? NSNumber)?.uint32Value ?? 0 }
        let other = Other(input), maker = number(kIOHIDVendorIDKey), model = number(kIOHIDProductIDKey), name = IOHIDDeviceGetProperty(device, kIOHIDProductKey as CFString) as? String ?? "Game controller"
        let count = description.withUnsafeBytes { readPadDescription(other.set, maker, model, $0.bindMemory(to: UInt8.self).baseAddress, UInt32($0.count)) }
        guard count > 0 else { return }
        let states = withUnsafeBytes(of: &other.set.pointee.states) { Array($0.bindMemory(to: X51Controller.self)) }
        other.places = (0..<Int(count)).map { input.addController(X51ControllerKind(states[$0].kind), name: name, maker: maker, model: model) }
        others[device] = other
        IOHIDDeviceRegisterInputReportCallback(device, other.buffer, 1024, { context, _, _, _, _, report, count in Unmanaged<Other>.fromOpaque(context!).takeUnretainedValue().take(report, count) }, Unmanaged.passUnretained(other).toOpaque())
    }

    private func remove(_ device: IOHIDDevice) { for place in others.removeValue(forKey: device)?.places ?? [] { if let place { input.removeController(place) } } }
}
