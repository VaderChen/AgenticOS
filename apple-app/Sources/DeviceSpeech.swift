import AVFoundation
import Speech

@available(iOS 26, macOS 26, *)
enum DeviceSpeech {
    case dictation(DictationTranscriber)
    case transcription(SpeechTranscriber)

    static func model(for locale: Locale) async -> Self? {
        if let supported = await DictationTranscriber.supportedLocale(equivalentTo: locale) {
            return .dictation(DictationTranscriber(locale: supported, preset: .progressiveShortDictation))
        }
        if SpeechTranscriber.isAvailable,
           let supported = await SpeechTranscriber.supportedLocale(equivalentTo: locale) {
            return .transcription(SpeechTranscriber(locale: supported, preset: .progressiveTranscription))
        }
        return nil
    }

    private var module: any LocaleDependentSpeechModule {
        switch self {
        case .dictation(let transcriber): transcriber
        case .transcription(let transcriber): transcriber
        }
    }

    func install(progress: (Progress?) -> Void) async throws {
        defer { progress(nil) }
        do {
            let selected = module
            let modules: [any SpeechModule] = [selected]
            if await AssetInventory.status(forModules: modules) == .installed {
                let reserved = Set(await AssetInventory.reservedLocales.map { $0.identifier(.bcp47) })
                if selected.selectedLocales.allSatisfy({ reserved.contains($0.identifier(.bcp47)) }) {
                    try Task.checkCancellation()
                    return
                }
            }
            guard let request = try await AssetInventory.assetInstallationRequest(supporting: modules) else {
                try Task.checkCancellation()
                return
            }
            progress(request.progress)
            try await request.downloadAndInstall()
            try Task.checkCancellation()
            guard await AssetInventory.status(forModules: modules) == .installed else {
                throw DesktopAudio.InputError.unavailable
            }
        } catch {
            try Task.checkCancellation()
            throw DesktopAudio.InputError.download(error.localizedDescription)
        }
    }

    func prepare(format: AVAudioFormat) async throws -> (SpeechAnalyzer, SpeechAudioStream) {
        let modules: [any SpeechModule] = [module]
        guard format.sampleRate > 0, format.channelCount > 0,
              let compatible = await SpeechAnalyzer.bestAvailableAudioFormat(compatibleWith: modules, considering: format)
        else { throw DesktopAudio.InputError.unavailable }
        let stream = try SpeechAudioStream(from: format, to: compatible)
        let analyzer = SpeechAnalyzer(modules: modules, options: .init(priority: .userInitiated, modelRetention: .lingering))
        try await analyzer.prepareToAnalyze(in: compatible)
        return (analyzer, stream)
    }

    func transcribe(_ stream: SpeechAudioStream, analyzer: SpeechAnalyzer,
                    update: @escaping @MainActor (String, Double) -> Void) async throws -> String {
        try await withTaskCancellationHandler {
            async let collected = results(update: update)
            do {
                guard let end = try await analyzer.analyzeSequence(stream.inputs) else {
                    throw DesktopAudio.InputError.noSpeech
                }
                try await analyzer.finalizeAndFinish(through: end)
                return try await collected
            } catch {
                await analyzer.cancelAndFinishNow()
                throw error
            }
        } onCancel: {
            stream.finish()
            Task { await analyzer.cancelAndFinishNow() }
        }
    }

    private func results(update: @MainActor (String, Double) -> Void) async throws -> String {
        var transcript = SpeechTranscript()
        switch self {
        case .dictation(let transcriber):
            for try await result in transcriber.results {
                transcript.append(String(result.text.characters), at: result.range, final: result.isFinal)
                await update(transcript.text, result.range.end.seconds)
            }
        case .transcription(let transcriber):
            for try await result in transcriber.results {
                transcript.append(String(result.text.characters), at: result.range, final: result.isFinal)
                await update(transcript.text, result.range.end.seconds)
            }
        }
        return transcript.text
    }
}

private struct SpeechTranscript {
    private var parts = [(range: CMTimeRange, text: String, final: Bool)]()

    mutating func append(_ text: String, at range: CMTimeRange, final: Bool) {
        parts.removeAll {
            (final || !$0.final) && ($0.range.start == range.start ||
                                    CMTimeRangeGetIntersection($0.range, otherRange: range).duration > .zero)
        }
        if !text.isEmpty { parts.append((range, text, final)) }
    }

    var text: String {
        parts.sorted { $0.range.start < $1.range.start }.map(\.text).joined()
    }
}

// AVAudioEngine 的 tap 緩衝區會重用。轉換後以自己的緩衝區交給辨識器。
@available(iOS 26, macOS 26, *)
final class SpeechAudioStream: @unchecked Sendable {
    let inputs: AsyncStream<AnalyzerInput>
    private let continuation: AsyncStream<AnalyzerInput>.Continuation
    private let converter: AVAudioConverter
    private let lock = NSLock()
    private var finished = false

    init(from source: AVAudioFormat, to target: AVAudioFormat) throws {
        guard let converter = AVAudioConverter(from: source, to: target) else {
            throw DesktopAudio.InputError.audioFormat
        }
        self.converter = converter
        (inputs, continuation) = AsyncStream.makeStream(bufferingPolicy: .bufferingOldest(96))
    }

    func append(_ source: AVAudioPCMBuffer) throws {
        guard source.frameLength > 0 else { return }
        try lock.withLock {
            guard !finished else { return }
            let ratio = converter.outputFormat.sampleRate / converter.inputFormat.sampleRate
            let frames = AVAudioFrameCount(ceil(Double(source.frameLength) * ratio)) + 32
            guard let buffer = AVAudioPCMBuffer(pcmFormat: converter.outputFormat, frameCapacity: frames) else {
                throw DesktopAudio.InputError.audioFormat
            }
            var error: NSError?
            var supplied = false
            let status = converter.convert(to: buffer, error: &error) { _, request in
                if supplied {
                    request.pointee = .noDataNow
                    return nil
                }
                supplied = true
                request.pointee = .haveData
                return source
            }
            if status == .error { throw error ?? DesktopAudio.InputError.audioFormat }
            if buffer.frameLength > 0 {
                if case .dropped = continuation.yield(AnalyzerInput(buffer: buffer)) {
                    throw DesktopAudio.InputError.audioOverrun
                }
            }
        }
    }

    func finish() {
        lock.withLock {
            if !finished {
                finished = true
                continuation.finish()
            }
        }
    }
}
