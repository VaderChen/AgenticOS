// swift-tools-version: 5.10
import PackageDescription

let package = Package(
    name: "AgenticOSLlama",
    platforms: [.iOS(.v17), .macOS(.v14)],
    products: [.library(name: "llama", targets: ["llama"])],
    targets: [
        .binaryTarget(
            name: "llama",
            url: "https://github.com/ggml-org/llama.cpp/releases/download/b13098/llama-b13098-xcframework.zip",
            checksum: "a7649dca2acb10f61a30bf977a1855883c5615a404cbc2f809f375077fb4fd7f"
        )
    ]
)
