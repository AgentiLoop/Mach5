import Foundation

/// A fixed set of processor registers or translation entries, kept in one raw buffer.
///
/// Not a Swift array: every instruction reads or writes general registers, and every
/// memory access reads or writes a translation entry, so the copy-on-write check and
/// bounds check an array performs on each access were among the interpreter's largest
/// costs.
///
/// Indices come from instruction fields that are masked to the register count, so they
/// are always in range; nothing here is checked at run time. It is a value holding a
/// pointer, not an object, so that reading a register costs no reference counting either:
/// the processor allocates the storage and gives it back in `deinit`.
public struct RegisterFile<Value: FixedWidthInteger> {
    @usableFromInline let storage: UnsafeMutablePointer<Value>
    public let count: Int

    public init(count: Int) {
        self.count = count
        storage = .allocate(capacity: count)
        storage.initialize(repeating: 0, count: count)
    }

    /// A view of `count` values of storage someone else owns and gives back.
    init(storage: UnsafeMutablePointer<Value>, count: Int) {
        self.storage = storage
        self.count = count
    }

    /// Gives the storage back. The owner calls this once, from its own `deinit`.
    public func deallocate() { storage.deallocate() }

    @inlinable public subscript(index: Int) -> Value {
        @inline(__always) get { storage[index] }
        @inline(__always) nonmutating set { storage[index] = newValue }
    }

    public func clear() { storage.update(repeating: 0, count: count) }

    /// Take the first `count` values of `values`, leaving the rest as they are.
    public func replace(with values: some Sequence<Value>) {
        for (index, value) in values.enumerated() where index < count { storage[index] = value }
    }

    public func withUnsafeBufferPointer<R>(_ body: (UnsafeBufferPointer<Value>) throws -> R) rethrows -> R {
        try body(UnsafeBufferPointer(start: storage, count: count))
    }

    public var values: [Value] { Array(UnsafeBufferPointer(start: storage, count: count)) }
}
