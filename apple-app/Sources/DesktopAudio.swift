import AVFoundation
import Speech

@MainActor
final class DesktopAudio: NSObject, AVSpeechSynthesizerDelegate {
    enum InputError: LocalizedError, Equatable {
        case microphonePermission, speechPermission, unavailable, noSpeech, audioFormat, audioOverrun

        case download(String)

        var errorDescription: String? {
            switch self {
            case .microphonePermission: return "請在系統設定允許 AgenticOS 使用麥克風。"
            case .speechPermission: return "請在系統設定允許 AgenticOS 使用語音辨識。"
            case .unavailable: return "目前語言的裝置端語音辨識無法使用。"
            case .download(let reason): return "無法安裝裝置端語音模型。\(reason)"
            case .audioFormat: return "目前的音訊格式無法供語音辨識使用。"
            case .audioOverrun: return "語音辨識來不及處理錄音，請再試一次。"
            case .noSpeech: return "沒有辨識到語音，請再試一次。"
            }
        }
    }

    private let speaker = AVSpeechSynthesizer()
    private var utterance: AVSpeechUtterance?
    private var playbackEnded: (() -> Void)?
    private var engine: AVAudioEngine?
    private var request: SFSpeechAudioBufferRecognitionRequest?
    private var recognizer: SFSpeechRecognizer?
    private var recognition: SFSpeechRecognitionTask?
    private var endStream: (() -> Void)?
    private var captureEnded: (() -> Void)?
    private var analysis: Task<Void, Never>?
    private var captureID: UUID?
    private var transcript = ""
    private var finishCapture: ((Result<String, Error>) -> Void)?
    private var deadline: Task<Void, Never>?
    var recording: Bool { engine != nil }
    var speaking: Bool { utterance != nil }

    override init() {
        super.init()
        speaker.delegate = self
    }

    func startInput(language: String, progress: (Progress?) -> Void, meter: @escaping (Int) -> Void,
                    preview: @escaping (String) -> Void, captureEnded: @escaping () -> Void,
                    completion: @escaping (Result<String, Error>) -> Void) async throws {
        cancelInput()
        stopSpeech()
        guard await AVCaptureDevice.requestAccess(for: .audio) else { throw InputError.microphonePermission }
        try Task.checkCancellation()
        let locale = Locale(identifier: language)
        if #available(iOS 26, macOS 26, *), let model = await DeviceSpeech.model(for: locale) {
            try await model.install(progress: progress)
            try Task.checkCancellation()
            let engine = try inputEngine()
            do {
                let (analyzer, stream) = try await model.prepare(format: engine.inputNode.outputFormat(forBus: 0))
                try Task.checkCancellation()
                let id = try startRecording(engine, meter: meter, write: stream.append, completion: completion)
                self.captureEnded = captureEnded
                endStream = stream.finish
                analysis = Task { [weak self] in
                    do {
                        let text = try await model.transcribe(stream, analyzer: analyzer) { [weak self] text in
                            guard let self, self.captureID == id else { return }
                            self.transcript = text
                            preview(text)
                        }
                        guard let self, self.captureID == id else { return }
                        self.transcript = text
                        self.completeInput(error: nil)
                    } catch {
                        guard let self, self.captureID == id else { return }
                        self.completeInput(error: error)
                    }
                }
            } catch {
                deactivateSession()
                throw error
            }
            return
        }

        let permission = await withCheckedContinuation { continuation in
            SFSpeechRecognizer.requestAuthorization { continuation.resume(returning: $0) }
        }
        try Task.checkCancellation()
        guard permission == .authorized else { throw InputError.speechPermission }
        guard let recognizer = SFSpeechRecognizer(locale: locale),
              recognizer.isAvailable, recognizer.supportsOnDeviceRecognition else { throw InputError.unavailable }
        let engine = try inputEngine()
        let request = SFSpeechAudioBufferRecognitionRequest()
        request.requiresOnDeviceRecognition = true
        request.shouldReportPartialResults = true
        request.taskHint = .dictation
        let id = try startRecording(engine, meter: meter, write: request.append, completion: completion)
        self.captureEnded = captureEnded
        self.request = request
        self.recognizer = recognizer
        recognition = recognizer.recognitionTask(with: request) { [weak self] result, error in
            let text = result?.bestTranscription.formattedString
            let final = result?.isFinal == true
            Task { @MainActor in
                guard let self, self.captureID == id else { return }
                if let text {
                    self.transcript = text
                    preview(text)
                }
                if final || error != nil { self.completeInput(error: error) }
            }
        }
    }

    private func inputEngine() throws -> AVAudioEngine {
        #if os(iOS)
        let session = AVAudioSession.sharedInstance()
        try session.setCategory(.playAndRecord, mode: .default, options: [.defaultToSpeaker, .allowBluetoothHFP])
        try session.setActive(true)
        #endif
        return AVAudioEngine()
    }

    private func startRecording(_ engine: AVAudioEngine, meter: @escaping (Int) -> Void,
                                write: @escaping (AVAudioPCMBuffer) throws -> Void,
                                completion: @escaping (Result<String, Error>) -> Void) throws -> UUID {
        let node = engine.inputNode
        let format = node.outputFormat(forBus: 0)
        guard format.sampleRate > 0, format.channelCount > 0 else {
            deactivateSession()
            throw InputError.unavailable
        }
        let id = UUID()
        node.installTap(onBus: 0, bufferSize: 2_048, format: format) { [weak self] buffer, _ in
            do {
                try write(buffer)
            } catch {
                Task { @MainActor in
                    if self?.captureID == id { self?.completeInput(error: error) }
                }
                return
            }
            guard let samples = buffer.floatChannelData?[0], buffer.frameLength > 0 else { return }
            let stride = max(1, Int(buffer.frameLength) / 128)
            var peak: Float = 0
            for index in Swift.stride(from: 0, to: Int(buffer.frameLength), by: stride) {
                peak = max(peak, abs(samples[index]))
            }
            let level = Int(min(100, peak * 160))
            Task { @MainActor in
                if self?.captureID == id, self?.recording == true { meter(level) }
            }
        }
        do {
            engine.prepare()
            try engine.start()
        } catch {
            node.removeTap(onBus: 0)
            deactivateSession()
            throw error
        }
        self.engine = engine
        captureID = id
        finishCapture = completion
        deadline = Task { [weak self] in
            try? await Task.sleep(for: .seconds(60))
            if !Task.isCancelled { self?.finishInput() }
        }
        return id
    }

    func finishInput() {
        guard let engine, let id = captureID else { return }
        engine.inputNode.removeTap(onBus: 0)
        engine.stop()
        self.engine = nil
        deadline?.cancel()
        captureEnded?()
        if let endStream {
            endStream()
            deadline = Task { [weak self] in
                try? await Task.sleep(for: .seconds(30))
                if !Task.isCancelled, self?.captureID == id { self?.completeInput(error: URLError(.timedOut)) }
            }
            return
        }
        request?.endAudio()
        deadline = Task { [weak self] in
            try? await Task.sleep(for: .seconds(2))
            if !Task.isCancelled, self?.captureID == id { self?.completeInput(error: nil) }
        }
    }

    func cancelInput() {
        guard captureID != nil else { return }
        captureID = nil
        deadline?.cancel()
        deadline = nil
        if let engine {
            engine.inputNode.removeTap(onBus: 0)
            engine.stop()
        }
        engine = nil
        analysis?.cancel()
        analysis = nil
        endStream?()
        endStream = nil
        captureEnded = nil
        recognition?.cancel()
        recognition = nil
        recognizer = nil
        request = nil
        finishCapture = nil
        transcript = ""
        deactivateSession()
    }

    private func completeInput(error: Error?) {
        let text = transcript.trimmingCharacters(in: .whitespacesAndNewlines)
        let completion = finishCapture
        let streaming = endStream != nil
        cancelInput()
        if let error, streaming || text.isEmpty {
            completion?(.failure(error))
        } else {
            completion?(text.isEmpty ? .failure(InputError.noSpeech) : .success(text))
        }
    }

    func speak(_ text: String, locale: String, ended: @escaping () -> Void) throws {
        stopSpeech()
        #if os(iOS)
        let session = AVAudioSession.sharedInstance()
        try session.setCategory(.playback, mode: .spokenAudio)
        try session.setActive(true)
        #endif
        let item = AVSpeechUtterance(string: text)
        item.voice = AVSpeechSynthesisVoice(language: locale)
        utterance = item
        playbackEnded = ended
        speaker.speak(item)
    }

    func stopSpeech() {
        guard let utterance else { return }
        speaker.stopSpeaking(at: .immediate)
        endPlayback(utterance)
    }

    private func endPlayback(_ item: AVSpeechUtterance) {
        guard utterance === item else { return }
        utterance = nil
        let ended = playbackEnded
        playbackEnded = nil
        deactivateSession()
        ended?()
    }

    nonisolated func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didFinish item: AVSpeechUtterance) {
        Task { @MainActor [weak self] in self?.endPlayback(item) }
    }

    nonisolated func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didCancel item: AVSpeechUtterance) {
        Task { @MainActor [weak self] in self?.endPlayback(item) }
    }

    private func deactivateSession() {
        #if os(iOS)
        try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
        #endif
    }
}
