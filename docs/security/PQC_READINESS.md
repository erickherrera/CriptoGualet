# Post-Quantum Readiness and Cryptographic Inventory

**Status:** Inventory + crypto-agility foundation + seed-vault v2 + signing seam implemented  
**Last updated:** 2026-12-04  
**Owner:** Security / Platform  
**Scope:** CriptoGualet desktop wallet, its outbound dependencies, and the release
and signing chain. CriptoGualet does not operate a VPN, an identity provider, or
a public TLS server. Those components are recorded below as external trust
boundaries rather than first-party code.

---

## 1. Executive summary

CriptoGualet is a non-custodial Bitcoin, Ethereum, and Litecoin wallet. Its
first-party public-key operation is **ECDSA on secp256k1**, used for BIP32/BIP44
key derivation and transaction signing. RSA and Diffie-Hellman are **not**
implemented in first-party code; they appear in the TLS/PKI ecosystem, the
Microsoft crypto stack, and the release toolchain.

The most important conclusion is that **the wallet's on-chain signature
algorithm is protocol-fixed**. A wallet cannot unilaterally replace secp256k1
with ML-DSA, any more than it can change Bitcoin's consensus rules. PQC
readiness for the wallet therefore has three distinct workstreams:

1. **Protect the trust boundary now** — TLS, code signing, release integrity,
   dependency supply chain, and long-lived encrypted backups.
2. **Make first-party code crypto-agile** — one policy layer, one transport
   layer, versioned data formats, and no algorithm names in feature code.
3. **Prepare for chain-level migration** — isolate signing behind an interface,
   track BIP-360/P2QRH and the Ethereum PQC roadmap, and require hardware
   wallet and vendor support before promising users a PQC address format.

The repository now includes the first two layers:

- `CryptoPolicy.h/.cpp` is the single source of truth for algorithm choice,
  work factors, TLS policy, and the cryptographic inventory.
- `TransportSecurity.h/.cpp` is the single outbound HTTP path. It enforces
  certificate verification, redirect refusal, response limits, TLS 1.2+
  minimums, and optional TLS 1.3 hybrid groups.
- `AES-256-GCM` is gated by the active policy rather than being selected ad hoc
  by callers.
- The seed vault now uses a **v2 self-describing envelope** with authenticated
  KDF/AEAD/MAC identifiers, iterations, nonce, tag, and ciphertext; legacy v1
  blobs remain readable.
- `Signer.h/.cpp` isolates secp256k1 signing behind a policy-selected interface,
  so `WalletAPI` and `EthereumService` no longer choose a signature algorithm.
- `scripts/check_crypto_boundaries.py` runs in CI and rejects direct
  `EVP_`, `BCrypt`, `secp256k1_`, `cpr::`, and `sqlite3_key` calls outside the
  approved modules.
- Release SBOM generation and the vendor/code-signing requirements template are
  in place.
- `test_crypto_policy` and `test_transport_security` make the policy, signer,
  seed-envelope, and transport invariants executable.

### Immediate priorities

| Priority | Action | Why first |
| --- | --- | --- |
| P0 | Inventory and protect code-signing/release keys and PKI trust | A forged release or update defeats every other control. Trust must outlive the migration. |
| P0 | Keep the seed vault and wallet backups under 256-bit symmetric protection; v2 envelope is implemented, backup/export migration remains | Seed backups copied today may be attacked later. |
| P1 | Roll out TLS 1.3 + `X25519MLKEM768` to every API provider after staging validation | Neutralizes harvest-now-decrypt-later for API sessions. |
| P1 | Require PQC support in all new vendor contracts and renewals | Procurement cycles are longer than engineering cycles. |
| P2 | Make all new data formats algorithm-agile and versioned (seed v2 done; DB/backup formats next) | Prevents a second, expensive migration when algorithms change again. |
| P3 | Track chain-level PQC signature standards | The wallet cannot solve this alone. |

---

## 2. Threat model and planning assumptions

### 2.1 Harvest now, decrypt later (HNDL)

An adversary can record TLS traffic today and decrypt it after a
cryptographically relevant quantum computer (CRQC) exists. This affects
**confidentiality of traffic**, not the seed phrase directly: the seed never
leaves the device and is not sent over TLS.

The wallet-specific HNDL exposure is different and more serious:

- **On-chain public keys and signatures are public forever.** If ECDSA becomes
  forgeable, an attacker can spend from addresses whose public keys are known.
  Moving funds to a new address is a user action; it cannot be patched by the
  vendor.
- **Encrypted seed backups and database copies** may be retained for years.
  AES-256 with a strong password remains a substantial barrier, but a weak
  password combined with a copied vault is the realistic offline attack path.
  PBKDF2 work factors and password policy matter more than quantum resistance
  for this asset.
- **Release artifacts and code-signing chains** must remain verifiable for the
  life of the installed software. A signature that is trusted today must still
  be trustworthy when the update channel is attacked years later.

### 2.2 AI cryptanalysis

There is no public evidence that AI has broken RSA, ECC, or Diffie-Hellman.
The planning assumption is that AI accelerates cryptanalysis research and
implementation attacks, and may weaken specific mathematical families
(including lattice-based schemes) faster than a standards cycle. The defense is
not a prediction about which family survives; it is **crypto-agility**: the
ability to replace an algorithm through configuration and a versioned data
format rather than an application rewrite.

### 2.3 What is in scope

| Component | In scope | Notes |
| --- | --- | --- |
| CriptoGualet source | Yes | C++20, Qt6 |
| Outbound API traffic | Yes | BlockCypher, Etherscan, CoinGecko, optional Bitcoin Core RPC |
| Release/signing pipeline | Yes | GitHub Actions, Windows installer, checksums |
| Third-party libraries | Yes | OpenSSL, libcurl/CPR, SQLCipher, libsecp256k1, libsodium, Qt |
| TLS certificates | Inventory only | Owned by API providers and CAs, not by this repo |
| VPN | None owned | If a corporate VPN is used, it is an external dependency |
| Identity provider | None owned | Local username/password + TOTP, no OIDC/SAML/SSO |
| mTLS | Not used | If added, see §7.3 |

---

## 3. Cryptographic inventory

The executable inventory lives in `Crypto::Inventory()` and can be printed by
`DescribeInventoryMarkdown()`. The table below is the reviewed baseline.

### 3.1 First-party application code

| ID | Algorithm | Where | Protects | Quantum risk | Data lifetime | Priority | Protocol-fixed |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `ecc-secp256k1` | ECDSA / secp256k1 | `backend/core/Crypto.cpp`, `backend/core/WalletAPI.cpp`, BIP32/BIP44 | Wallet keys, transaction authorization, on-chain identity | Shor-broken | Decades | P0 | **Yes** |
| `aes-256-gcm` | AES-256-GCM | `backend/core/Crypto.cpp` (seed and DB blob encryption) | BIP39 seed, long-lived wallet records | Grover-reduced | Decades | P2 | No |
| `sqlcipher` | SQLCipher AES-256-CBC + HMAC-SHA512 | `backend/database/src/DatabaseManager.cpp` | User accounts, wallet metadata, transaction history, TOTP state | Grover-reduced | Long | P2 | No |
| `pbkdf2-sha512` | PBKDF2-HMAC-SHA512 | `backend/core/Crypto.cpp`, `WalletRepository.cpp` | Wallet/database keys from user password | Grover-reduced | Decades | P2 | No |
| `pbkdf2-sha256` | PBKDF2-HMAC-SHA256 | `backend/core/Auth.cpp` | Password hashes; machine-bound seed key | Grover-reduced | Long | P2 | No |
| `hmac-sha256` | HMAC-SHA256 | `backend/core/Crypto.cpp`, `Auth.cpp` | Seed verifier, backup-code integrity | Grover-reduced | Long | P2 | No |
| `sha-256` | SHA-256 | `backend/core/Crypto.cpp` | Address checksums, BIP32 inputs, backup-code hashes | Grover-reduced | Long | P2 | No |
| `hmac-sha1-totp` | HMAC-SHA1 | `backend/core/Crypto.cpp` (TOTP only) | Second-factor codes | Grover-reduced | Long | P2 | **Yes** |
| `keccak-256` | Keccak-256 | `backend/core/Crypto.cpp` | Ethereum addresses | Grover-reduced | Decades | P3 | **Yes** |
| `windows-dpapi` | Windows DPAPI | `backend/core/Auth.cpp` (`seed_vault/`), `Crypto.cpp` | Machine-bound seed files | Unknown / OS-dependent | Decades | P2 | No |
| `shared-symbols-legacy` | CryptoAPI `PROV_RSA_FULL` RNG + duplicate SHA-256 | `backend/utils/SharedSymbols.cpp` | Legacy address helper; not the wallet signing path | Unknown / OS-dependent | Session | P1 | No |

Notes:

- **secp256k1 is the dominant wallet risk.** It is already isolated in
  `Crypto.cpp`/`WalletAPI.cpp`, but the signature scheme is dictated by the
  supported chains. Do not describe a wallet release as "post-quantum safe"
  until the chain, hardware wallet, and recovery tooling support a PQC or
  hybrid signature scheme.
- **AES-256-GCM is not the emergency.** Grover's algorithm reduces a 256-bit
  key to roughly 128-bit classical security; it does not make AES-256
  practical to brute-force. Keep 256-bit keys and focus on password strength,
  nonce discipline, and envelope versioning.
- **HMAC-SHA1 is limited to RFC 6238 TOTP.** It must not spread to new
  integrity or password uses. TOTP's SHA-1 requirement is a protocol
  constraint, not an endorsement of SHA-1 generally.
- **PBKDF2 is quantum-weakened only marginally**, but it is password-based and
  therefore the weakest part of the seed-vault design. Evaluate Argon2id for
  new records while retaining legacy verification.
- **`PROV_RSA_FULL` in `SharedSymbols.cpp` is an RNG provider name, not an RSA
  operation.** It is still a legacy CryptoAPI path and should be replaced with
  `BCryptGenRandom` or the project RNG wrapper; the inventory records it so the
  name is not mistaken for an unmanaged RSA dependency.
- **`Auth::CreatePasswordHash` still defaults to 100,000 PBKDF2 iterations.**
  The repository path uses 600,000 and the wallet KDF uses 600,000. Raise or
  retire the legacy helper, and migrate new password records to a versioned
  hash format with Argon2id as the target.

### 3.2 External APIs and TLS

| Endpoint | Purpose | TLS handled by | Current authentication | Hybrid readiness (probed 2026-12-04) |
| --- | --- | --- | --- | --- |
| `https://api.blockcypher.com` | Bitcoin/Litecoin chain data, broadcast | CPR → libcurl → OpenSSL/Schannel | RSA/ECDSA certificate | **Negotiates `X25519MLKEM768`** (TLS 1.3; 74–80 ms handshake from one test vantage point) |
| `https://api.etherscan.io` | Ethereum chain data | CPR → libcurl → OpenSSL/Schannel | RSA/ECDSA certificate | **Falls back to `x25519`** even when hybrid is offered; open provider action |
| `https://api.coingecko.com` | Price data | CPR → libcurl → OpenSSL/Schannel | RSA/ECDSA certificate | **Negotiates `X25519MLKEM768`** (TLS 1.3; 71–77 ms) |
| `https://assets.coingecko.com` | Token icons | Qt Network | RSA/ECDSA certificate | **Negotiates `X25519MLKEM768`** (31 ms) via the probe; Qt/OS backend still needs validation |
| Local Bitcoin Core RPC | Optional user-configured node | CPR or Qt Network | Basic auth + TLS if HTTPS | Local operator responsibility |

The probe offered `X25519MLKEM768:X25519:P-256` with OpenSSL 3.5.2 and TLS
1.3. Results are a single-network snapshot, not a provider SLA. Repeat the
probe from each deployment region and supported OS before enabling the
`pqc-transition` profile.

| Provider | Observed 2026-12-04 | Action | Owner | Target |
| --- | --- | --- | --- | --- |
| BlockCypher | Hybrid negotiated | Keep in canary; monitor fallback | Platform | Done |
| CoinGecko / assets | Hybrid negotiated | Keep in canary; monitor fallback | Platform | Done |
| Etherscan | Classical `x25519` fallback | Open provider ticket; require hybrid date in renewal; keep classical path | Vendor mgmt | Q2 2027 |

Important distinction: **hybrid key exchange protects the session, not the
server's identity.** A TLS 1.3 `X25519MLKEM768` handshake still authenticates
the server with an RSA or ECDSA certificate unless the provider deploys an
ML-DSA certificate or a composite certificate. Do not claim full PQC
authentication from a hybrid key-exchange deployment alone.

No first-party finite-field Diffie-Hellman is implemented. TLS 1.2 can still
negotiate DHE or ECDHE depending on the provider's cipher preference; TLS 1.3
uses ECDHE or hybrid groups. Pinning a cipher/group policy is a follow-up once
the provider matrix is known.

### 3.3 Third-party libraries and platform cryptography

| Dependency | Cryptographic role | Version / source | Migration note |
| --- | --- | --- | --- |
| libsecp256k1 | secp256k1 ECDSA, BIP32 tweaks | vcpkg | Protocol-fixed; monitor upstream and chain standards |
| OpenSSL | SHA-2, HMAC, PBKDF2, AES-GCM, TLS (Linux build) | vcpkg (OpenSSL 3.5.x in the Linux build) | Required for ML-KEM/ML-DSA; pin and patch |
| Windows BCrypt / CNG | SHA-2, HMAC, PBKDF2, AES-GCM, RNG | Windows OS | PQC availability depends on Windows version; verify per supported OS |
| Windows DPAPI | Machine/user-bound seed encryption | Windows OS | OS-managed; wrap in a versioned envelope |
| SQLCipher | AES-256-CBC + HMAC-SHA512 database encryption | vcpkg (Windows) | Pin; test cipher/KDF changes with a migration |
| libsodium | RNG and secure memory zeroization | vcpkg | Not a public-key dependency in this app |
| CPR / libcurl | Outbound HTTPS | vcpkg | Centralized in `TransportSecurity`; never call directly from feature code |
| Qt Network | Icon downloads and RPC connection test | Qt 6 | Uses platform TLS; no app-level hybrid control |
| libqrencode | QR rendering only | vcpkg | No cryptographic operations |
| nlohmann-json | Serialization only | vcpkg | No cryptographic operations |

### 3.4 PKI, code signing, VPN, and identity providers

| Asset / provider | Algorithm | Lifetime | Priority | Action |
| --- | --- | --- | --- | --- |
| GitHub Actions OIDC / release workflow | RSA/ECDSA TLS and signing ecosystem | Long | P0 | Require short-lived OIDC tokens; protect workflow permissions; plan PQC signing pilot |
| Windows Authenticode / installer signature | RSA or ECDSA code-signing certificate | 3–5+ years | P0 | Inventory certificate chain; require PQC/composite roadmap from CA and signing service |
| Release checksums (`checksums.txt`) | SHA-256 | Permanent | P0 | Keep SHA-256; sign checksums with an offline release key; publish verification instructions |
| API provider TLS certificates | RSA/ECDSA | 90 days–1 year | P1 | Provider must publish TLS 1.3 + hybrid support and PQC certificate roadmap |
| Corporate VPN (if used) | IKEv2/IPsec or TLS; ECDH/RSA | Session / long-term config | P1 | Require ML-KEM hybrid support in VPN vendor; no split-tunnel by default |
| Corporate IdP (if introduced) | OIDC/SAML; RSA/ECDSA signatures | Long | P1 | Require PQC/hybrid roadmap, crypto-agility, and algorithm-agility contract terms |
| mTLS (if introduced) | RSA/ECDSA client certs | Long | P1 | Prefer hybrid TLS + composite/PQC certs; avoid long-lived client certs |

---

## 4. Long-lived data prioritization

The migration order is driven by **confidentiality lifetime**, not by the age
of the algorithm.

| Asset | Where it lives | Required lifetime | Current protection | HNDL / quantum concern | Priority |
| --- | --- | --- | --- | --- | --- |
| BIP39 mnemonic | Device memory, encrypted seed vault, user backup | Decades | DPAPI + AES-256-GCM + PBKDF2 | Copied vault + weak password; not directly TLS | **P0** |
| Derived private keys | On-demand memory only | Decades | Never persisted; wiped after use | Address reuse exposes public keys; ECDSA forgery risk | **P0** |
| Wallet database | Local SQLCipher file | 5–15+ years | SQLCipher AES-256-CBC + HMAC-SHA512 | Offline copy; password/KDF strength | P1 |
| Transaction history | SQLCipher + provider APIs | Permanent | DB encryption; TLS in transit | Privacy and financial records | P1 |
| TOTP secret / backup codes | DB and local memory | Years | AES/SQLCipher; SHA-256 hashes | Long-lived authenticator secrets | P1 |
| Audit logs | Local logs/`audit.log` | Compliance-dependent | Filesystem permissions | May contain metadata, not keys | P1 |
| API tokens | Settings/DB, request memory | Until rotation | SQLCipher; TLS | HNDL of API sessions; token reuse | P1 |
| Code-signing key/certificate | CI/HSM/CA | 5+ years | Provider/HSM | Forged updates; long trust lifetime | **P0** |
| Release artifacts/checksums | GitHub releases | Permanent | SHA-256 + signature | Verification must survive algorithm changes | **P0** |
| On-chain addresses/public keys | Public blockchain | Permanent | Protocol | ECDSA forgery after CRQC; cannot be rotated without a transaction | **P0** (chain-dependent) |

### 4.1 Why the seed vault is first, but not the same as TLS

Encrypting the seed with AES-256 is already the right primitive; the risk is
the **outer envelope and password work factor**, not the bulk cipher. The
implemented seed-vault v2 format is:

```text
magic[8] | version[1] | kdf_id[1] | aead_id[1] | mac_id[1] | reserved[1]
| iterations[4, big-endian] | salt (separate column) | nonce[12] | tag[16]
| ciphertext[...]
```

New writes use v2. The header is authenticated as AES-GCM AAD and bound into
the password verifier, so changing an algorithm identifier, work factor, or
ciphertext causes decryption to fail. Existing v1 blobs remain readable and are
covered by a compatibility test. The work factor is also persisted in
`encrypted_seeds.key_derivation_iterations` and carried through
`Crypto::EncryptedSeed`, so changing the policy work factor does not strand
existing seed vaults. The same versioning discipline should be applied to
database key metadata and any future encrypted backup export.

The v2 format makes it possible to migrate to Argon2id, AES-256-GCM-SIV, or a
hybrid wrapping scheme without guessing how old data was produced. Adding a new
algorithm still requires an implementation in `Crypto.cpp`, but it no longer
requires a feature-code rewrite.

### 4.2 Why "migrate the seed to ML-KEM" is not a valid plan

ML-KEM is a key-encapsulation mechanism, not a replacement for a blockchain
signature. The wallet can use ML-KEM to protect an **offline backup envelope**
or a **transport session**, but the on-chain spend still requires an ECDSA
signature that the network accepts. The meaningful chain migration is a new
address type/consensus rule (for example BIP-360-style P2QRH proposals), plus
hardware wallet and recovery support. Until that exists, the correct statement
is: "the wallet's data at rest uses quantum-resistant symmetric cryptography;
its on-chain signatures remain classical and are tracked as a chain-level
risk."

---

## 5. Crypto-agility architecture

### 5.1 One policy, no algorithm names in feature code

`backend/core/include/CryptoPolicy.h` defines the process-wide `Crypto::Policy`:

- `aead`, key/nonce/tag sizes
- `hash`
- `kdf` and work factor
- `mac`
- `signature` (explicitly protocol-fixed)
- `totp_mac` (the only SHA-1 exception)
- TLS minimum version, group list, and hybrid switch

Feature code calls the `Crypto::` primitives; it does not call OpenSSL,
BCrypt, or libsecp256k1 directly. `AES_GCM_Encrypt`/`Decrypt` now reject a
policy that does not select AES-256-GCM, and the wallet/database KDF reads its
work factor from the policy.

Profiles (selected at process start):

| Profile | TLS minimum | Groups | Hybrid | Use |
| --- | --- | --- | --- | --- |
| `compatibility` | 1.2 | library default | No | Old providers or constrained platforms |
| `balanced` (default) | 1.2 | `X25519:P-256` | No | Safe default until hybrid is validated |
| `pqc-transition` | 1.3 | `X25519MLKEM768:X25519:P-256` | Yes | Staged hybrid rollout |

Environment overrides:

```bash
CRIPTOGUALET_CRYPTO_PROFILE=pqc-transition
CRIPTOGUALET_TLS_MIN_VERSION=1.3
CRIPTOGUALET_TLS_GROUPS=X25519MLKEM768:X25519:P-256
CRIPTOGUALET_PQC_HYBRID=1
```

The policy is validated at startup by the diagnostics path and by
`test_crypto_policy`. An invalid profile, a TLS 1.2 hybrid combination, or an
ML-KEM group without the hybrid switch is rejected rather than silently
downgraded.

### 5.2 One transport path

`backend/blockchain/TransportSecurity.h` owns outbound HTTP. It enforces:

- HTTPS only, except explicit loopback HTTP for a local Bitcoin node
- certificate and hostname verification
- redirects disabled
- bounded response bodies
- no CR/LF in headers
- TLS minimum from the policy
- optional hybrid group via `CURLOPT_SSL_EC_CURVES` and fail-closed behavior
  when hybrid is configured but unsupported

`BlockCypher`, `EthereumService`, `PriceService`, and `BitcoinProvider` now use
this path instead of calling CPR directly. This is the practical meaning of
"route everything through centralized, configurable libraries": future changes
to TLS, pinning, timeouts, or proxy policy happen in one file.

Qt Network still handles token icon downloads and the settings RPC test. That
is a separate TLS stack; it should be migrated to the same policy when Qt
exposes a portable hybrid-group configuration, or the icon path should be
treated as non-sensitive and documented as an exception.

### 5.3 Next agility steps

1. **Extend the v2 envelope to database blobs and backup exports**; the seed
   vault now has algorithm IDs, but generic database blobs still use the legacy
   `[IV][TAG][ciphertext]` layout.
2. **`Signer` interface implemented** so secp256k1 is an implementation, not a
   call site. Extend it with a PQC/hybrid implementation and chain capability
   registry when the supported networks expose one.
3. **Add build-time dependency policy**: pin OpenSSL/BoringSSL, require a
   minimum version for ML-KEM, and verify the SBOM generated by the release
   workflow.
4. **Source guard implemented** in `scripts/check_crypto_boundaries.py` and
   wired into CI. It fails if `EVP_`, `BCrypt`, `secp256k1_`, `cpr::`, or
   `sqlite3_key` appears outside the approved files, preventing agility from
   eroding through convenience calls.
5. **Key rotation**: separate data-encryption keys from password-derived keys
   where possible, and document rotation for the SQLCipher key and seed-vault
   envelope.

---

## 6. Hybrid cryptography deployment

### 6.1 TLS

Target: TLS 1.3 with `X25519MLKEM768` first, then `X25519`, then `P-256`.
`X25519MLKEM768` combines X25519 with ML-KEM-768 (FIPS 203). A compromise of
either algorithm still leaves the other protecting the session.

Rollout gates:

1. Confirm the TLS backend supports the group:
   - Linux/OpenSSL 3.5+: yes (`X25519MLKEM768`).
   - Windows Schannel: depends on Windows build and curl backend; test on every
     supported OS. If unsupported, `TransportSecurity` fails closed when
     `hybrid_key_exchange=true`.
2. Run staging handshakes against every provider and record negotiated
   protocol, cipher, group, certificate chain size, and handshake latency.
3. Enable `CRIPTOGUALET_CRYPTO_PROFILE=pqc-transition` for a canary cohort.
4. Monitor failure rate and fallback. A successful TLS 1.2 connection is **not**
   hybrid; it must be counted as a fallback, not a success.
5. Expand to all users only after the provider matrix is green.

Do not enable hybrid by default until step 2 is complete. The default
`balanced` profile avoids breaking providers that do not yet support the group,
while keeping the switch one environment variable away.

### 6.2 VPN

CriptoGualet does not ship a VPN. If the organization uses one:

- Require IKEv2/IPsec or TLS-based VPN with ML-KEM hybrid key exchange.
- Disable aggressive mode, IKEv1, and weak DH groups.
- Use certificate-based authentication with a PQC/composite roadmap.
- Treat the VPN as a P0/P1 external dependency in vendor reviews.

### 6.3 mTLS and identity providers

CriptoGualet does not currently use mTLS or an external IdP. If either is added:

- Use hybrid TLS key exchange and prefer PQC or composite certificates.
- Avoid long-lived client certificates; use short-lived credentials.
- Require the IdP to support crypto-agility, algorithm identifiers, and a
  published PQC roadmap.
- Do not assume OIDC/SAML signature algorithms can be swapped independently of
  the IdP and relying parties.

### 6.4 Certificate and signature sizes

Hybrid **key exchange** adds a large ClientHello key share (ML-KEM-768
encapsulation key is 1184 bytes; the ciphertext is 1088 bytes) but does not
enlarge the server certificate. PQC **authentication** is the part that grows
certificate chains: ML-DSA-65 public keys are 1952 bytes and signatures are
3309 bytes, before encoding and chain overhead. Budget for:

- larger Certificate and CertificateVerify messages,
- possible fragmentation at 1280-byte MTU,
- more round trips on lossy links,
- larger installer and update metadata only if signatures are embedded.

---

## 7. Performance and vendor readiness

### 7.1 Benchmark matrix

| Dimension | Baseline | Hybrid target | Method |
| --- | --- | --- | --- |
| TLS handshake p50/p95 | Current TLS 1.2/1.3 | Record delta; target p95 increase ≤ 2× or ≤ 50 ms, whichever is tighter | `openssl s_time`, `curl -w`, staging harness |
| Connection failure rate | Current | < 0.1% during canary | Client telemetry, no secrets |
| Certificate chain size | Current | Record; alert if > 8 KB | `openssl s_client -showcerts` |
| Packet fragmentation | Current | No material retransmission increase at MTU 1280/1500 | Wireshark/tcpdump |
| CPU per handshake | Current | < 5% additional CPU at expected connection rate | Profiler |
| Memory per connection | Current | Record; ML-KEM adds ~2 KB of key material | Profiler |
| Throughput | Current | No regression beyond noise | `iperf3`/API load test |
| Mobile/desktop battery | Current | No user-visible regression | Platform power profiler |

These are starting gates, not universal SLOs. Tune them with the actual
provider latency and user population.

### 7.2 Test procedure

1. Build the release candidate with the target OpenSSL/BoringSSL and curl.
2. For each endpoint, run 100+ handshakes from a staging network and record
   protocol, cipher, group, chain bytes, and latency.
3. Repeat over IPv4/IPv6, with 1280-byte MTU, and on each supported OS.
4. Enable the canary profile; compare failure and latency distributions.
5. Keep a kill switch (`CRIPTOGUALET_CRYPTO_PROFILE=balanced`) and document it
   in the release runbook.
6. Archive the evidence with the release; vendor claims are not evidence.

The offline test suite is deterministic. A live hybrid canary check is available
by opting in:

```bash
CRIPTOGUALET_CRYPTO_PROFILE=pqc-transition \
CRIPTOGUALET_PQC_NETWORK_TEST=1 \
./test_transport_security
```

This performs one request to BlockCypher with the policy's hybrid group and
fails closed if the TLS backend cannot configure it.

### 7.3 Vendor and contract requirements

Add these clauses to new contracts and renewals:

- Support for NIST FIPS 203 (ML-KEM), FIPS 204 (ML-DSA), and FIPS 205
  (SLH-DSA), or a documented hybrid equivalent.
- TLS 1.3 with `X25519MLKEM768` (or a documented hybrid group), with a
  published date for enablement.
- PQC certificate/signature roadmap, including composite certificates and
  code-signing support.
- Crypto-agility: algorithm identifiers, versioned protocols, configurable
  algorithms, and no hardcoded algorithm assumptions in device firmware.
- 90-day notice before removing or changing a cryptographic algorithm.
- SBOM, VEX, vulnerability disclosure, and security patch SLAs.
- Performance data for PQC handshakes and certificate chains.
- Export-control and FIPS validation status where applicable.
- Source escrow or long-term support for security-critical components.

### 7.4 Provider questionnaire (minimum)

1. Which TLS versions and groups do you support today?
2. When will `X25519MLKEM768` be enabled by default?
3. Do you support PQC or composite certificates? Which algorithms?
4. How do you communicate algorithm deprecations?
5. Can you provide a cryptographic inventory and SBOM?
6. What is the measured handshake and chain-size impact of your PQC rollout?
7. What happens to existing clients during the transition?

---

## 8. Migration roadmap

### Wave 0 — Inventory and protect the trust boundary (0–3 months)

- Land this inventory and the `CryptoPolicy`/`TransportSecurity` foundations.
- Inventory code-signing certificates, HSM/CI access, release keys, and
  checksum signing.
- Require PQC clauses in all new vendor contracts.
- Source guard is wired into CI; release SBOM generation is added to the release workflow.
- Seed-vault v2 envelope is implemented with legacy v1 read compatibility;
  validate migration/rollback on a production-like vault.

**Exit criteria:** every cryptographic call site has an owner; no direct
OpenSSL/BCrypt/secp256k1/CPR calls outside approved modules; release keys have
documented custody and rotation.

### Wave 1 — Hybrid transport and release integrity (3–9 months)

- Stage TLS 1.3 + `X25519MLKEM768` against all API providers.
- Enable for a canary cohort, then production, with a kill switch.
- Pilot ML-DSA or composite signatures for release artifacts.
- Roll out and monitor seed-vault v2; plan the database/backup envelope.
- Add PQC/hybrid checks to the vendor scorecard.

**Exit criteria:** all sensitive API traffic uses hybrid key exchange where
supported; classical fallback is measured and explained; release signatures
have a documented PQC pilot.

### Wave 2 — Data and identity migration (9–18 months)

- Migrate new password hashes to Argon2id (or another reviewed memory-hard
  KDF), keeping legacy verification.
- Extend the implemented `Signer` abstraction with a chain capability registry.
- Track BIP-360/P2QRH and Ethereum PQC proposals; add test vectors when
  available.
- Require hardware wallet and recovery-tool support before enabling any PQC
  address type.

**Exit criteria:** new data formats are algorithm-agile; signing is isolated;
chain migration has a tested prototype or a documented decision to wait.

### Wave 3 — Chain-level PQC (18–36+ months, ecosystem-dependent)

- Enable PQC/hybrid address types only when the network, wallets, explorers,
  and recovery tools support them.
- Retire classical-only paths when the ecosystem no longer requires them.
- Re-run the inventory and update the risk register at least annually.

**Exit criteria:** users can move funds to a PQC-protected address with
recovery and hardware-wallet support; no vendor claims are accepted without
interoperability evidence.

---

## 9. Residual risks and exceptions

| Risk | Why it remains | Mitigation |
| --- | --- | --- |
| secp256k1 ECDSA is quantum-vulnerable | Bitcoin/Ethereum/Litecoin consensus requires it | Isolate signing; avoid address reuse; track chain PQC standards; plan migration |
| TLS server authentication is still RSA/ECDSA | PQC certificates are not broadly deployed | Hybrid key exchange protects confidentiality; require provider PQC cert roadmap |
| Windows Schannel may not expose hybrid groups | OS/backend dependent | Fail closed when hybrid is required; test per OS; fall back explicitly |
| Qt Network bypasses `TransportSecurity` | Separate TLS stack; used for icons and RPC test | Treat icon traffic as non-sensitive; migrate RPC test to the shared client or add a Qt TLS policy |
| DPAPI is OS-managed | Microsoft controls the algorithm and key protection | Wrap in a versioned envelope; validate supported Windows versions |
| Password-derived keys depend on password strength | PBKDF2 is not a password-quality control | Enforce password policy, rate limiting, and Argon2id for new records |
| No HSM for release signing | CI/runner compromise risk | Short-lived OIDC, least privilege, offline/HSM signing for production |

---

## 10. Acceptance criteria and KPIs

- **Inventory coverage:** 100% of first-party crypto call sites mapped to an
  owner and a record in `Crypto::Inventory()`.
- **No direct primitives:** zero `EVP_`, `BCrypt`, `secp256k1_`, or `cpr::`
  calls outside `Crypto`, `TransportSecurity`, and approved tests.
- **Policy validity:** `test_crypto_policy` passes in CI; no release with an
  invalid profile.
- **Transport policy:** `test_transport_security` passes; no production HTTP
  endpoint except explicit loopback.
- **Hybrid readiness:** every production API provider has a recorded
  handshake result and a documented fallback.
- **Release integrity:** every release has a signed checksum manifest and a
  documented verification command.
- **Vendor readiness:** 100% of new/renewed contracts include the PQC and
  crypto-agility clauses.
- **Data migration:** seed-vault v2 envelope implemented, with legacy v1 read
  compatibility covered by tests; database/backup envelopes remain in scope.

---

## 11. References

- NIST FIPS 203 — ML-KEM
- NIST FIPS 204 — ML-DSA
- NIST FIPS 205 — SLH-DSA
- IETF TLS 1.3 hybrid key exchange (`X25519MLKEM768`)
- BIP-39, BIP-32, BIP-44 (wallet standards)
- BIP-360 / P2QRH discussions (chain-level PQC, informational)
- OWASP Password Storage Cheat Sheet
- OpenSSL 3.5 provider documentation
- libcurl `CURLOPT_SSL_EC_CURVES`
- Windows CNG / Schannel documentation
- [PQC Vendor and Code-Signing Requirements](PQC_VENDOR_REQUIREMENTS.md)

---

## Appendix A — Code map

| Path | Role |
| --- | --- |
| `backend/core/include/CryptoPolicy.h` | Policy model, profiles, inventory records |
| `backend/core/CryptoPolicy.cpp` | Environment loading, validation, inventory rendering |
| `backend/core/Crypto.cpp` | Primitive implementations; policy gate on AEAD/KDF; v2 seed envelope |
| `backend/core/Signer.cpp` | Secp256k1 `Signer` implementation; policy-selected signing seam |
| `backend/core/include/Signer.h` | Signature-provider interface |
| `backend/blockchain/include/TransportSecurity.h` | Outbound request/TLS policy API |
| `backend/blockchain/TransportSecurity.cpp` | CPR/libcurl enforcement and hybrid group setup |
| `backend/blockchain/BlockCypher.cpp` | BlockCypher client (uses TransportSecurity) |
| `backend/blockchain/EthereumService.cpp` | Etherscan client (uses TransportSecurity) |
| `backend/blockchain/PriceService.cpp` | CoinGecko client (uses TransportSecurity) |
| `backend/blockchain/BitcoinProvider.cpp` | Local RPC + provider selection (uses TransportSecurity) |
| `Tests/test_crypto_policy.cpp` | Policy/inventory/signer/seed-envelope checks |
| `Tests/test_transport_security.cpp` | Endpoint and TLS-policy checks |
| `scripts/check_crypto_boundaries.py` | CI guard against direct primitive/transport calls |

## Appendix B — How to print the live inventory

```cpp
#include "CryptoPolicy.h"

std::cout << Crypto::DescribePolicy();
std::cout << Crypto::DescribeInventoryMarkdown();
```

Or run the test binaries:

```bash
./test_crypto_policy
./test_transport_security
```
