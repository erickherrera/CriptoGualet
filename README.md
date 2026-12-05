# CriptoGualet

[![CI](https://github.com/erickherrera/CriptoGualet/actions/workflows/ci.yml/badge.svg)](https://github.com/erickherrera/CriptoGualet/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.cppreference.com/w/cpp/20)
[![Qt6](https://img.shields.io/badge/Qt-6.5+-green.svg)](https://www.qt.io/)

CriptoGualet is a **non-custodial, cross-platform cryptocurrency wallet** designed for high-security digital asset management. Built with **C++20** and the **Qt6 Framework**, it combines a professional-grade backend with a modern, theme-aware user interface.

---

## 🚀 Key Features

*   **Multi-Chain Support**: Native support for **Bitcoin (BTC)**, **Ethereum (ETH)**, and **Litecoin (LTC)** with BIP-44 derivation.
*   **Encrypted Storage**: All sensitive data is stored in a locally encrypted **SQLCipher/SQLite3** database using machine-specific hardware identifiers.
*   **BIP-39/BIP-44 Standards**: Industry-standard mnemonic seed phrases and hierarchical deterministic (HD) wallet generation.
*   **Modern UI/UX**:
    *   **Theming**: Multiple built-in themes (Dark Blue, Light Blue, Purple Crypto) with smooth transitions and a loading overlay.
    *   **Responsive Design**: Optimized for various screen sizes, including ultra-wide monitors.
*   **System Diagnostics**: Built-in security verification and cryptographic health checks.
*   **Secure Networking**: Multi-provider support (BlockCypher, Bitcoin RPC) with optional fallback mechanisms.

---

## 🛠 Prerequisites

To build CriptoGualet, ensure you have the following installed:

*   **C++ Compiler**: Clang (v16+) or MSVC (VS 2022 17.10+) supporting **C++20**.
*   **CMake**: Version 3.21 or later.
*   **Qt6**: Version 6.5+ (specifically `Qt6::Widgets`, `Qt6::Gui`, `Qt6::Network`, `Qt6::Concurrent`).
*   **vcpkg**: Microsoft's C++ package manager (used for all backend dependencies).
*   **NSIS**: (Optional) For building the Windows Installer.

---

## 🏗 Building the Project

The project uses **CMake Presets** for a streamlined configuration process.

### 1. Clone the Repository
```bash
git clone https://github.com/erickherrera/CriptoGualet.git
cd CriptoGualet
```

### 2. Install Dependencies
Ensure `VCPKG_ROOT` is set in your environment, then the build system will automatically handle dependencies defined in `vcpkg.json`.

### 3. Configure and Build
The default local Windows build uses **MSVC**. A **ClangCL** preset is also available:

**MSVC (default):**
```powershell
cmake --preset windows-msvc
cmake --build --preset windows-msvc
```

**ClangCL:**
```powershell
cmake --preset windows-clang
cmake --build --preset windows-clang
```

**Release:**
```powershell
cmake --build --preset windows-msvc --config Release
```

### 4. Helper Scripts
PowerShell wrappers are available for the common flows:

```powershell
# MSVC Debug (configure + build)
.\scripts\build.ps1

# ClangCL Debug
.\scripts\build.ps1 -Preset windows-clang

# Release
.\scripts\build.ps1 -Configuration Release

# Build and run tests
.\scripts\test.ps1 -Build
```

Use `-Clean`, `-Target <name>`, `-SkipConfigure`, `-ConfigureOnly`, or `-Filter <regex>` as needed.

---

## 📦 Distribution & Packaging

To generate a professional Windows Installer (`.exe`) or a portable archive (`.zip`), run CPack from the release build directory:

```powershell
cd out/build/windows-msvc
cpack -G NSIS -C Release
```

---

## 🔒 Security Architecture

*   **Memory Safety**: Critical cryptographic secrets (mnemonic, private keys) are securely wiped from memory immediately after use.
*   **Encrypted DB**: The database key is never stored; it is derived at runtime using a combination of user password and hardware-bound secrets.
*   **Two-Factor Authentication**: Support for TOTP (Google Authenticator, Authy) for sensitive operations.
*   **No Centralized Storage**: Your keys never leave your device. CriptoGualet does not have a "cloud" component for your funds.
*   **Post-Quantum Readiness**: Centralized `CryptoPolicy` and `TransportSecurity` layers, a live cryptographic inventory, and a staged hybrid TLS (`X25519MLKEM768`) rollout. See [PQC Readiness](docs/security/PQC_READINESS.md).

---

## 🧪 Testing

CriptoGualet includes an extensive test suite for its cryptographic and repository layers:

```powershell
ctest --preset windows-msvc
```

---

## 🔄 CI/CD Pipeline

CriptoGualet uses **GitHub Actions** for continuous integration. Every pull request and push to `master` must pass:

| Check | Status | Description |
|-------|--------|-------------|
| **Code Formatting** | ✅ Required | `clang-format` with Google style |
| **Security Scan** | ✅ Required | Trivy vulnerability scanner |
| **Build (Release)** | ✅ Required | MSVC Release configuration |
| **Run Tests** | ✅ Required | CTest with Release configuration |
| **Static Analysis** | ✅ Required | `clang-tidy` on backend/src code |

### Running Checks Locally

Before pushing, run the local build and test wrappers:

```powershell
.\scripts\build.ps1
.\scripts\test.ps1
```

For detailed CI/CD documentation, see [docs/CI_CD.md](docs/CI_CD.md).

For contribution guidelines, see [CONTRIBUTING.md](CONTRIBUTING.md).

---

## 📂 Project Structure

*   **`backend/`**: Core logic including cryptography (`secp256k1`), blockchain APIs, and the database repository layer.
*   **`frontend/qt/`**: The Qt6 implementation, containing all UI components, custom widgets, and theme management.
*   **`assets/`**: Static resources like the BIP-39 wordlist required for seed generation.
*   **`resources/`**: Icons, logos, and Qt resource files (`.qrc`).
*   **`Tests/`**: Unit and integration tests for cryptographic correctness and repository integrity.
*   **`ProjectGuides/`**: Detailed documentation on architecture, UI design, and development workflows.

---

## 📖 Development Guides

For more in-depth information, please refer to our internal guides:
*   [System Architecture](ProjectGuides/SYSTEM_ARCHITECTURE.md)
*   [Multi-Chain Design](ProjectGuides/MULTI_CHAIN_ARCHITECTURE.md)
*   [UI & Theming Guide](ProjectGuides/QT_UI_ARCHITECTURE.md)
*   [Release & Packaging](ProjectGuides/RELEASE_GUIDE.md)

---

## 📄 License

Copyright (c) 2026 CriptoGualet Team

This project is licensed under the **MIT License**. See the [LICENSE](LICENSE) file for details.
