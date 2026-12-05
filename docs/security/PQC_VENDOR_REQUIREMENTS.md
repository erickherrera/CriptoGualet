# PQC Vendor and Code-Signing Requirements

**Purpose:** reusable requirements for new vendors, renewals, SDKs, hosting
providers, VPN/IdP operators, certificate authorities, and code-signing
services. These clauses translate the CriptoGualet PQC roadmap into
procurement and release-engineering checklists.

**Owner:** Security / Vendor Management  
**Review cadence:** every renewal and at least annually  
**Related:** [PQC Readiness and Cryptographic Inventory](PQC_READINESS.md)

---

## 1. Mandatory contract clauses

A vendor that terminates TLS, signs artifacts, provides identity, or supplies
cryptographic software must accept these clauses or document an approved
exception.

1. **Standards support.** Support NIST FIPS 203 (ML-KEM), FIPS 204 (ML-DSA),
   and FIPS 205 (SLH-DSA), or a documented hybrid equivalent, in current or
   committed releases.
2. **Hybrid TLS.** Support TLS 1.3 with `X25519MLKEM768` (or a documented
   hybrid group) and publish the enablement date.
3. **Crypto-agility.** Algorithm identifiers are explicit and versioned;
   algorithms are configurable or replaceable without a protocol rewrite; no
   undocumented hardcoded algorithm assumptions in firmware or SDKs.
4. **Deprecation notice.** At least 90 days' notice before removing a TLS
   version, cipher suite, group, signature algorithm, or certificate type.
5. **PQC certificate roadmap.** Publish dates for ML-DSA, composite, or
   hybrid certificates, including code-signing and client-certificate support.
6. **Evidence.** Provide an SBOM, VEX, cryptographic inventory, and measured
   handshake/certificate-size data for PQC modes.
7. **Vulnerability handling.** Maintain a security contact, disclosure policy,
   and patch SLA appropriate to the service's criticality.
8. **Long-term support.** Security fixes and algorithm updates remain available
   for the contracted support period, including after a PQC migration.
9. **Export and validation.** Disclose export-control classification and FIPS
   validation status where applicable.
10. **No silent downgrade.** A hybrid/PQC-enabled client must not silently fall
    back to classical-only cryptography without a logged, observable event.

---

## 2. TLS and API providers

Required from BlockCypher, Etherscan, CoinGecko, and any future API provider:

- TLS 1.3 preferred; TLS 1.2 accepted only with ECDHE and a documented PQC
  migration date.
- `X25519MLKEM768` supported and enabled, with `X25519`/`P-256` fallback.
- SHA-256 or stronger certificate chains; no SHA-1.
- OCSP stapling or equivalent revocation support.
- Published cryptographic inventory and certificate-chain size.
- A test endpoint or staging window for hybrid validation.
- Written notice of algorithm changes and certificate authority changes.

Acceptance evidence: a staging handshake transcript showing protocol, cipher,
negotiated group, certificate-chain bytes, and latency from each deployment
region.

---

## 3. VPN requirements

If a corporate or remote-access VPN is in scope:

- IKEv2/IPsec or TLS-based VPN with ML-KEM hybrid key exchange.
- No IKEv1, aggressive mode, or static finite-field DH groups.
- Certificate-based authentication with a PQC/composite roadmap.
- Split tunneling disabled by default; DNS and IPv6 handled explicitly.
- Device posture and revocation integrated with the identity provider.

---

## 4. Identity provider and mTLS requirements

If an external IdP, SSO, or mTLS is introduced:

- Hybrid TLS key exchange and a PQC/composite certificate roadmap.
- Algorithm-agile OIDC/SAML signing configuration with published key rollover.
- Short-lived credentials; no long-lived client certificates by default.
- Support for hardware-backed authenticators and WebAuthn/passkeys.
- Clear key-rotation and incident-response procedures.

---

## 5. Code signing and release integrity

### 5.1 Required controls

- Release artifacts and checksum manifests are signed before publication.
- Signing keys are stored in an HSM or an equivalent offline/controlled
  environment; CI receives only short-lived, least-privilege credentials.
- Every release records: signer identity, certificate chain, timestamp,
  artifact digest, and verification command.
- Verification is documented for users and automated in CI.
- Classical signatures remain valid during the transition; PQC or composite
  signatures are added alongside them, not substituted without a compatibility
  plan.
- Revocation and key-compromise procedures are tested at least annually.

### 5.2 PQC pilot checklist

- [ ] Confirm the CA/signing service supports ML-DSA or composite certificates.
- [ ] Confirm the target OS/installer verifies the chosen signature type.
- [ ] Test chain size, install time, and update size in staging.
- [ ] Publish both classical and PQC verification paths during the pilot.
- [ ] Record a rollback plan and a maximum acceptable verification failure rate.
- [ ] Do not claim "PQC-signed" until an independent verifier confirms it.

### 5.3 Evidence to retain

- Signing certificate chain and algorithm identifiers.
- HSM/CA audit log excerpt for the release.
- Checksums and signature files.
- Verification transcript from a clean machine.
- Exception approval, if any control is not met.

---

## 6. Vendor questionnaire

1. Which TLS versions, cipher suites, and key-exchange groups are enabled
   today, and in which regions?
2. When will `X25519MLKEM768` be enabled by default?
3. Do you support ML-DSA, SLH-DSA, or composite certificates? Which products
   and dates?
4. How do you announce algorithm deprecations and certificate changes?
5. Can you provide an SBOM, VEX, and cryptographic inventory?
6. What is the measured handshake latency and certificate-chain size impact of
   your PQC mode?
7. What happens to existing clients if hybrid negotiation fails?
8. Where are your signing keys stored, and who can use them?
9. What is your incident-response contact and patch SLA?
10. What is your long-term support commitment for PQC and classical fallback?

---

## 7. Internal acceptance checklist

- [ ] Vendor response references a specific release, not a general roadmap.
- [ ] Hybrid handshake validated from the production deployment regions.
- [ ] Fallback behavior is logged and observable.
- [ ] Certificate-chain and handshake measurements are within the performance
      gates in the PQC readiness plan.
- [ ] Contract includes the clauses in §1 or an approved exception.
- [ ] Security and procurement owners sign off.
- [ ] Renewal date and PQC milestone are tracked in the risk register.

---

## 8. Exceptions

An exception must record:

- the unmet requirement,
- the compensating control,
- the residual risk owner,
- the expiration date,
- the migration milestone that closes the exception.

Exceptions without an expiration date are not approved.
