import Foundation

enum LinuxRuntimeError: LocalizedError {
    case invalidELF
    case inaccessibleMemory(UInt64)
    case unsupportedInstruction(UInt32, UInt64)
    case instructionLimit
    case unavailableTool
    case toolFailed(Int, String)

    var errorDescription: String? {
        switch self {
        case .invalidELF: "無法載入 ARM64 Linux ELF。"
        case let .inaccessibleMemory(address): "客體無法存取位址 0x\(String(address, radix: 16))。"
        case let .unsupportedInstruction(instruction, address):
            "客體位址 0x\(String(address, radix: 16)) 的指令 0x\(String(instruction, radix: 16)) 尚未實作。"
        case .instructionLimit: "Linux 工具已超過執行上限。"
        case .unavailableTool: "找不到可執行的 Linux 工具。"
        case let .toolFailed(status, output): "Linux 工具結束狀態為 \(status)。\(output)"
        }
    }
}

struct LinuxToolResult: Equatable, Sendable {
    let exitStatus: Int
    let stdout: String
    let stderr: String
}

/// 將隨 App 附帶的靜態 ARM64 ELF 載入隔離的客體記憶體。
struct LinuxRuntime {
    private struct Segment {
        let start: UInt64
        let flags: UInt32
        var bytes: [UInt8]

        var end: UInt64 { start + UInt64(bytes.count) }
    }

    private static let maxImageSize = 2 * 1024 * 1024
    private static let stackBase: UInt64 = 0x0000_7fff_fffe_0000
    private static let stackSize = 64 * 1024
    private static let readPermission: UInt32 = 4
    private static let writePermission: UInt32 = 2
    private static let executePermission: UInt32 = 1
    private static let outputLimit = 64 * 1024

    private var memory: [Segment]
    private var registers = [UInt64](repeating: 0, count: 31)
    private var stack = stackBase + UInt64(stackSize)
    private var pc: UInt64
    private var stdout = [UInt8]()
    private var stderr = [UInt8]()

    init(elf: Data) throws {
        guard (64...Self.maxImageSize).contains(elf.count) else { throw LinuxRuntimeError.invalidELF }
        let bytes = [UInt8](elf)
        func field(_ offset: Int, _ size: Int) -> UInt64 {
            Self.littleEndian(bytes[offset..<offset + size])
        }
        guard bytes.prefix(7).elementsEqual([0x7f, 0x45, 0x4c, 0x46, 2, 1, 1]),
              field(16, 2) == 2, field(18, 2) == 183, field(20, 4) == 1,
              field(52, 2) == 64, field(54, 2) == 56,
              let tableStart = Int(exactly: field(32, 8)), tableStart <= bytes.count else {
            throw LinuxRuntimeError.invalidELF
        }
        let count = Int(field(56, 2))
        guard (1...64).contains(count), count * 56 <= bytes.count - tableStart else {
            throw LinuxRuntimeError.invalidELF
        }

        var loaded = [Segment]()
        var availableBytes = Self.maxImageSize
        for index in 0..<count {
            let header = tableStart + index * 56
            let type = field(header, 4)
            // PT_DYNAMIC 與 PT_INTERP 需要動態連結器。
            guard type != 2, type != 3 else { throw LinuxRuntimeError.invalidELF }
            guard type == 1 else { continue }
            let flags = UInt32(field(header + 4, 4))
            let address = field(header + 16, 8)
            guard let fileOffset = Int(exactly: field(header + 8, 8)), fileOffset <= bytes.count,
                  let fileSize = Int(exactly: field(header + 32, 8)), fileSize <= bytes.count - fileOffset,
                  let memorySize = Int(exactly: field(header + 40, 8)),
                  fileSize <= memorySize, memorySize <= availableBytes,
                  address <= Self.stackBase, UInt64(memorySize) <= Self.stackBase - address,
                  flags & (Self.writePermission | Self.executePermission) != (Self.writePermission | Self.executePermission)
            else { throw LinuxRuntimeError.invalidELF }
            guard memorySize > 0 else { continue }
            let end = address + UInt64(memorySize)
            guard !loaded.contains(where: { address < $0.end && $0.start < end }) else {
                throw LinuxRuntimeError.invalidELF
            }
            var contents = Array(bytes[fileOffset..<fileOffset + fileSize])
            contents.append(contentsOf: repeatElement(0, count: memorySize - fileSize))
            loaded.append(Segment(start: address, flags: flags, bytes: contents))
            availableBytes -= memorySize
        }
        let entry = field(24, 8)
        guard entry.isMultiple(of: 4), loaded.contains(where: {
            $0.flags & Self.executePermission != 0 && entry >= $0.start && entry < $0.end
        }) else { throw LinuxRuntimeError.invalidELF }
        loaded.append(Segment(start: Self.stackBase, flags: Self.readPermission | Self.writePermission,
                              bytes: [UInt8](repeating: 0, count: Self.stackSize)))
        memory = loaded
        pc = entry
    }

    mutating func run() throws -> LinuxToolResult {
        for _ in 0..<50_000 {
            let address = pc
            guard address.isMultiple(of: 4) else { throw LinuxRuntimeError.inaccessibleMemory(address) }
            let instruction = UInt32(Self.littleEndian(try read(address, count: 4, permission: Self.executePermission)))
            pc += 4
            if instruction == 0xd400_0001 { // SVC #0
                if let status = systemCall() {
                    return LinuxToolResult(exitStatus: status, stdout: String(decoding: stdout, as: UTF8.self),
                                           stderr: String(decoding: stderr, as: UTF8.self))
                }
            } else {
                try execute(instruction, at: address)
            }
        }
        throw LinuxRuntimeError.instructionLimit
    }

    private func location(_ address: UInt64, count: Int, permission: UInt32) throws -> (Int, Range<Int>) {
        guard count >= 0, let index = memory.firstIndex(where: {
            $0.flags & permission != 0 && address >= $0.start && address < $0.end && UInt64(count) <= $0.end - address
        }) else { throw LinuxRuntimeError.inaccessibleMemory(address) }
        let offset = Int(address - memory[index].start)
        return (index, offset..<offset + count)
    }

    private func read(_ address: UInt64, count: Int, permission: UInt32 = readPermission) throws -> ArraySlice<UInt8> {
        let (index, range) = try location(address, count: count, permission: permission)
        return memory[index].bytes[range]
    }

    private mutating func write(_ address: UInt64, bytes: [UInt8]) throws {
        let (index, range) = try location(address, count: bytes.count, permission: Self.writePermission)
        memory[index].bytes.replaceSubrange(range, with: bytes)
    }

    private static func littleEndian(_ bytes: ArraySlice<UInt8>) -> UInt64 {
        bytes.enumerated().reduce(0) { $0 | UInt64($1.element) << ($1.offset * 8) }
    }

    private func register(_ index: Int, wide: Bool = true, useStack: Bool = false) -> UInt64 {
        let value = index == 31 ? (useStack ? stack : 0) : registers[index]
        return wide ? value : value & 0xffff_ffff
    }

    private mutating func setRegister(_ index: Int, _ value: UInt64, wide: Bool = true, useStack: Bool = false) {
        let result = wide ? value : value & 0xffff_ffff
        if index < 31 {
            registers[index] = result
        } else if useStack {
            stack = result
        }
    }

    private static func branchTarget(_ address: UInt64, immediate: UInt32, bits: Int) -> UInt64 {
        let offset = (Int64(immediate) << (64 - bits)) >> (64 - bits)
        return address &+ UInt64(bitPattern: offset * 4)
    }

    // A64 ARM instruction encodings, evaluated against virtual registers only.
    private mutating func execute(_ insn: UInt32, at address: UInt64) throws {
        let wide = insn >> 31 == 1
        let destination = Int(insn & 31)
        let source = Int(insn >> 5 & 31)
        switch insn {
        case _ where insn & 0x7f80_0000 == 0x5280_0000: // MOVZ
            let shift = Int(insn >> 21 & 3) * 16
            guard wide || shift < 32 else { throw LinuxRuntimeError.unsupportedInstruction(insn, address) }
            setRegister(destination, UInt64(insn >> 5 & 0xffff) << shift, wide: wide)
        case _ where insn & 0x3f80_0000 == 0x1100_0000: // ADD/SUB immediate, no flags
            let immediate = UInt64(insn >> 10 & 0xfff) << (insn & (1 << 22) == 0 ? 0 : 12)
            let value = register(source, wide: wide, useStack: true)
            let result = insn & (1 << 30) == 0 ? value &+ immediate : value &- immediate
            setRegister(destination, result, wide: wide, useStack: true)
        case _ where insn & 0x3f20_0000 == 0x0b00_0000: // ADD/SUB shifted register, no flags
            let amount = Int(insn >> 10 & 63)
            let shift = insn >> 22 & 3
            guard (wide || amount < 32), shift != 3 else { throw LinuxRuntimeError.unsupportedInstruction(insn, address) }
            let input = register(Int(insn >> 16 & 31), wide: wide)
            let operand: UInt64
            switch shift {
            case 0: operand = input << amount
            case 1: operand = input >> amount
            default:
                operand = wide ? UInt64(bitPattern: Int64(bitPattern: input) >> amount)
                    : UInt64(UInt32(bitPattern: Int32(bitPattern: UInt32(input)) >> amount))
            }
            let value = register(source, wide: wide)
            setRegister(destination, insn & (1 << 30) == 0 ? value &+ operand : value &- operand, wide: wide)
        case _ where insn & 0xff80_0000 == 0x3900_0000: // STRB/LDRB, unsigned immediate
            let pointer = register(source, useStack: true) &+ UInt64(insn >> 10 & 0xfff)
            if insn & (1 << 22) == 0 {
                try write(pointer, bytes: [UInt8(truncatingIfNeeded: register(destination))])
            } else {
                let byte = Self.littleEndian(try read(pointer, count: 1))
                setRegister(destination, byte, wide: false)
            }
        case _ where insn & 0x7e00_0000 == 0x3400_0000: // CBZ/CBNZ
            let nonzero = register(destination, wide: wide) != 0
            if nonzero == (insn & (1 << 24) != 0) {
                pc = Self.branchTarget(address, immediate: insn >> 5 & 0x7ffff, bits: 19)
            }
        case _ where insn & 0x7c00_0000 == 0x1400_0000: // B/BL
            if wide { registers[30] = pc }
            pc = Self.branchTarget(address, immediate: insn & 0x03ff_ffff, bits: 26)
        case _ where insn & 0xffff_fc1f == 0xd65f_0000: // RET
            pc = register(source)
        default:
            throw LinuxRuntimeError.unsupportedInstruction(insn, address)
        }
    }

    private mutating func systemCall() -> Int? {
        func errno(_ value: Int64) -> UInt64 { UInt64(bitPattern: -value) }
        let argument = registers[0]
        switch UInt32(truncatingIfNeeded: registers[8]) {
        case 64: // write
            guard argument == 1 || argument == 2 else { registers[0] = errno(9); return nil }
            let bufferSize = argument == 1 ? stdout.count : stderr.count
            let count = Int(min(registers[2], UInt64(Self.outputLimit - bufferSize)))
            if count == 0 {
                registers[0] = registers[2] == 0 ? 0 : errno(28)
            } else if let bytes = try? read(registers[1], count: count) {
                if argument == 1 { stdout.append(contentsOf: bytes) } else { stderr.append(contentsOf: bytes) }
                registers[0] = UInt64(count)
            } else {
                registers[0] = errno(14)
            }
        case 93, 94: // exit, exit_group
            return Int(argument & 255)
        case 160: // uname, six 65-byte fields (Linux new_utsname)
            let fields = ["Linux", "agenticos", "0.1.0-agenticos", "AgenticOS userspace", "aarch64", "(none)"]
            let bytes = fields.flatMap { value in Array(value.utf8) + [UInt8](repeating: 0, count: 65 - value.utf8.count) }
            do {
                try write(argument, bytes: bytes)
                registers[0] = 0
            } catch {
                registers[0] = errno(14)
            }
        default:
            registers[0] = errno(38) // ENOSYS
        }
        return nil
    }
}

enum LinuxTools {
    static let systemName = "linux_uname"

    static func invoke(name: String, arguments: String, executable: URL? = nil) throws -> String {
        guard name == systemName,
              let data = arguments.data(using: .utf8),
              let values = try JSONSerialization.jsonObject(with: data) as? [String: Any], values.isEmpty,
              let tool = executable ?? Bundle.main.url(forResource: "linux-uname", withExtension: "elf") else {
            throw LinuxRuntimeError.unavailableTool
        }
        var runtime = try LinuxRuntime(elf: Data(contentsOf: tool))
        let result = try runtime.run()
        guard result.exitStatus == 0 else { throw LinuxRuntimeError.toolFailed(result.exitStatus, result.stderr) }
        return result.stdout.trimmingCharacters(in: .whitespacesAndNewlines)
    }
}
