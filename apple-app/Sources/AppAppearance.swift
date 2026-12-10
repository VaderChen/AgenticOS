import SwiftUI

enum AppLanguage: String, CaseIterable {
    case automatic, english = "en", traditionalChinese = "zh-Hant", japanese = "ja", korean = "ko"

    var locale: Locale {
        if self != .automatic { return Locale(identifier: rawValue) }
        for preference in Locale.preferredLanguages {
            let language = Locale.Language(identifier: preference)
            switch language.languageCode?.identifier {
            case "en": return Locale(identifier: "en")
            case "zh": return Locale(identifier: "zh-Hant")
            case "ja": return Locale(identifier: "ja")
            case "ko": return Locale(identifier: "ko")
            default: continue
            }
        }
        return Locale(identifier: "en")
    }
}

enum AppPalette: String, CaseIterable {
    case bright, soft, pastel, dark

    var scheme: ColorScheme { self == .dark ? .dark : .light }

    var surface: Color {
        switch self {
        case .bright: .white
        case .soft: Color(red: 0.96, green: 0.94, blue: 0.91)
        case .pastel: Color(red: 0.93, green: 0.95, blue: 0.99)
        case .dark: Color(red: 0.11, green: 0.12, blue: 0.14)
        }
    }
}
