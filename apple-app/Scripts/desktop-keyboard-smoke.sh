#!/bin/sh
# 使用合成的 AppKit 事件，不傳送系統按鍵，也不讀取使用者的輸入。
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/aos-keyboard.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
{
    echo '#include "linux/ui/input-text.h"'
    sed -n '/^uint8_t aos_desktop_key_character(/,/^}/p' apple-app/Native/DesktopBridge.c
} > "$work/layout.h"
{
    cat <<'SWIFT'
import AppKit

@MainActor final class LinuxDesktopProcess {
    var keys: [UInt32] = []
    var bytes: [UInt8] = []
    var pressed = Set<UInt32>()
    func send(_ msg: [Any]) {
        precondition(msg[0] as? String == "key")
        let key = msg[1] as! UInt32
        let action = msg[2] as! Int
        keys.append(key)
        if action == 0 {
            precondition(pressed.remove(key) != nil)
        } else {
            precondition(pressed.insert(key).inserted == (action == 1))
            let byte = aos_desktop_key_character(key, pressed.contains(42))
            if byte != 0 { bytes.append(byte) }
        }
    }
}
@MainActor
SWIFT
    sed -n '/^private struct DesktopKeyboard {/,/^}/p' apple-app/Sources/DesktopCanvas.swift
    cat <<'SWIFT'
@main struct Check {
    @MainActor static func main() {
        let desktop = LinuxDesktopProcess()
        var keyboard = DesktopKeyboard()
        func key(_ text: String, _ code: UInt16 = 0, _ flags: NSEvent.ModifierFlags = [],
                 repeatKey: Bool = false, leaveHeld: Bool = false) {
            func event(_ type: NSEvent.EventType, repeatKey: Bool = false) -> NSEvent {
                NSEvent.keyEvent(with: type, location: .zero, modifierFlags: type == .keyDown ? flags : [],
                                 timestamp: 0, windowNumber: 0, context: nil, characters: type == .keyDown ? text : "",
                                 charactersIgnoringModifiers: text, isARepeat: repeatKey, keyCode: code)!
            }
            precondition(keyboard.keyDown(event(.keyDown), to: desktop))
            if repeatKey { precondition(keyboard.keyDown(event(.keyDown, repeatKey: true), to: desktop)) }
            if !leaveHeld {
                keyboard.keyUp(event(.keyUp), to: desktop)
                precondition(desktop.pressed.isEmpty)
            }
        }
        let sample = Array(UInt8(32)...126)
        for c in sample { key(String(UnicodeScalar(c))) }
        precondition(desktop.bytes == sample)
        desktop.bytes.removeAll()
        key("aZ9+@b._-!")
        key("q", 0, .shift)
        key("A", 0, .capsLock)
        key("b", 11, repeatKey: true)
        key("z", 6, .shift)
        precondition(desktop.bytes == Array("aZ9+@b._-!qAbbz".utf8))
        desktop.bytes.removeAll()
        key("字")
        key("a字b")
        precondition(desktop.bytes.isEmpty)
        desktop.keys.removeAll()
        key("v", 9, .command)
        key("", 123)
        key("", 51)
        key("", 36)
        key("c", 8, .control, leaveHeld: true)
        keyboard.release(to: desktop)
        precondition(desktop.keys == [125,47,47,125,105,105,14,14,28,28,29,46,46,29])
        precondition(desktop.pressed.isEmpty)
        print("鍵盤測試通過，涵蓋 95 個可列印 ASCII 字元、多字元事件、修飾鍵、連按、導覽及失焦釋放。")
    }
}
SWIFT
} > "$work/check.swift"
swiftc -parse-as-library -module-cache-path "$work/modules" -import-objc-header "$work/layout.h" \
    -I "$PWD" "$work/check.swift" -o "$work/check"
"$work/check"
