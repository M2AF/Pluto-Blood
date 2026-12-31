# Pluto — Native Linux Browser in Blood (+ Rust Upstream)

This repository contains the full native Linux (`x86_64`) rewrite of the **Pluto** browser in the [Blood](https://blood-lang.org/) programming language (GTK 4 + WebKitGTK 6.0), alongside the original **Rust** implementation (Linux & Windows) under [`rust/`](rust/).

## Highlights of the Native Blood Rewrite

- **Floating frosted-glass islands** (`PlutoStage` dual-pass backdrop blur + cubic-eased frame-clock animation, `PlutoBarLayout`, `PlutoIcon` GSK path strokes)
- **Magic Guard (`libpluto_guard.so`)**: native Blood `cdylib` loaded directly into WebKitGTK `WebKitWebProcess` workers, running a pure-Blood Adblock Plus network filter engine (domain-suffix hash map, token-bucket index, regex fallback) over EasyList + EasyPrivacy + `magicmoney-unbreak.txt` + Public Suffix List, plus 128-bit FNV-1a phishing protection
- **Password Manager**: GNOME Keyring / Secret Service (`org.freedesktop.secrets`) over D-Bus with save/update offers, field-focus autofill, reveal/copy, and RFC 4180 multi-browser CSV import
- **Downloads, Sleeping Tabs & Self-Updates**: live progress panel, idle tab discarding (preserving tabs with typed input), and SHA-256-verified `.deb` updates with tab restoration
- **MCP AI Agents (`pluto --mcp`)**: stdio JSON-RPC 2.0 MCP server over `0600` `SO_PEERCRED` Unix sockets with background off-screen tab rendering, JPEG screenshots, per-site permissions, progress notifications, and live cancellation

## Quick Start (Linux — Blood)

Build inside the Ubuntu 24.04 Podman/Docker dev container and run natively on Linux (Wayland or X11):

```bash
./container/build.sh build
./run-pluto.sh
```

Run Blood checks and unit tests:

```bash
./container/build.sh blood check
./container/build.sh blood test
```

Package `.deb` and portable `.tar.gz` release archives for Linux (Blood):

```bash
./container/build.sh bash /src/packaging/package-blood.sh
```

## Releases

GitHub Releases include clearly labeled builds for both implementations and platforms:

- **Linux (Blood)**: `.deb` package and portable `.tar.gz` (`x86_64`)
- **Linux (Rust)**: `.deb` package (`x86_64`)
- **Windows (Rust)**: standalone `Pluto.exe` (`x86_64`)

## License

MIT — see [LICENSE](LICENSE) and [THIRD-PARTY-LICENSES.txt](THIRD-PARTY-LICENSES.txt).
