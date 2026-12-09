import AVFoundation
import Speech

@available(iOS 26, macOS 26, *)
enum DeviceSpeech {
    case dictation(DictationTranscriber)
    case transcription(SpeechTranscriber)

    static func model(for locale: Locale) async -> Self? {
        if let supported = await DictationTranscriber.supportedLocale(equivalentTo: locale) {
            return .dictation(DictationTranscriber(locale: supported, preset: .longDictation))
        }
        if SpeechTranscriber.isAvailable,
           let supported = await SpeechTranscriber.supportedLocale(equivalentTo: locale) {
            return .transcription(SpeechTranscriber(locale: supported, preset: .transcription))
        }
        return nil
    }

    private var modules: [any SpeechModule] {
        switch self {
        case .dictation(let transcriber): [transcriber]
        case .transcription(let transcriber): [transcriber]
        }
    }

    func install(progress: (Progress?) -> Void) async throws {
        defer { progress(nil) }
        do {
            if let request = try await AssetInventory.assetInstallationRequest(supporting: modules) {
                progress(request.progress)
                try await request.downloadAndInstall()
            }
            try Task.checkCancellation()
            guard await AssetInventory.status(forModules: modules) == .installed else {
                throw DesktopAudio.InputError.unavailable
            }
        } catch {
            try Task.checkCancellation()
            throw DesktopAudio.InputError.download(error.localizedDescription)
        }
    }

    func transcribe(_ url: URL) async throws -> String {
        let analyzer = SpeechAnalyzer(modules: modules)
        let file = try AVAudioFile(forReading: url)
        try await analyzer.start(inputAudioFile: file, finishAfterFile: true)
        return try await withTaskCancellationHandler {
            var text = ""
            switch self {
            case .dictation(let transcriber):
                for try await result in transcriber.results where result.isFinal {
                    text += String(result.text.characters)
                }
            case .transcription(let transcriber):
                for try await result in transcriber.results where result.isFinal {
                    text += String(result.text.characters)
                }
            }
            try Task.checkCancellation()
            return text
        } onCancel: {
            Task { await analyzer.cancelAndFinishNow() }
        }
    }
}
