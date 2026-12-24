import Metal

/// This Mac's GPU, and one line in which all its work for the Mach5 stands: what is handed over first is done first,
/// whoever hands it over.
public enum SharedGPU {
    public static let device = MTLCreateSystemDefaultDevice()
    public static let queue = device?.makeCommandQueue()
}
