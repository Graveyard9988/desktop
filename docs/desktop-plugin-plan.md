# desktop plugins design

## status

Windows x64 is the initial target. The offline tools recognize two independent
formats: a metadata preview and a data-only translation glossary with bounded
literal substitutions. See [format, example and CLI](../tools/desktop-plugins/README.md).
The preview does not authorize an import. Neither format supplies executable
code, authenticates a publisher, or installs Android plugins.

The Android inuGram provider couples its JavaScript host API to JNI and Android
classes. The exteraGram provider uses Python, Chaquopy and provider DEX. A
compatible CPU or language does not make those packages compatible with Desktop.
Android engine catalogs are not Desktop packages. Advertise only the API
that the Desktop host actually enforces.

## Offline review

The [scanner CLI](../tools/desktop-plugins/README.md#offline-scanner) uses a
local Rust snapshot of the Android engine scanner 1.1.0, engine revision
`fbea5227bdc75ac1f432d76553a7fe44d49b6f9e`. Keeping the parser, bounded
artifact traversal and schema together preserves rule IDs and local flow
analysis without shipping an Android loader. Pin Desktop changes separately
with `RULESET_VERSION` and the crate lockfile. Keep the synthetic regressions
when syncing. No Android binaries, sample downloads or sibling checkout are
needed to run the tool.

The C++ importer scans the decoded source in memory. It shows high and
medium risk findings, plus the first unsupported dependency it detects.
High-risk imports require an unchecked acknowledgement. A saved unsupported
package can be removed or replaced but has no Run control. The scanner is
heuristic. It can flag comments or miss aliases, computed calls and invalid
syntax. It does not run a plugin to inspect it. The independent Rust scanner
still reports risks and has no role in granting execution.

## Local execution on Windows x64

Open **Settings → entinyGram → Desktop plugins → Local packages**. The switch
defaults off. Import one UTF-8 file up to 64 KiB. Each account holds up to
eight packages. Saving never starts code. Open a saved package, review its
access, check the session permission and save. Reopen a running package for
settings and actions or clear the permission to stop it.

The registry retains the old two-field records. The old selection flag is
ignored. The client rechecks the account, switch and registry before starting
the reviewed bytes. Execution permission lasts for the current session only.
Turning off the switch, replacing or removing a package, or ending its session
stops the process. The encrypted account Vault holds settings under a key
derived from the complete package bytes. A different payload starts clean.

| Input | Desktop subset |
| --- | --- |
| inuGram `.inu.js` | Userscript header, API 1, top-level script, `inu.onUnload`, disposers, account slot, `localStorage`, toast and simple bulletin, settings pages with check, select and button rows |
| exteraGram `.plugin` or `.py` | Literal `__id__` and `__name__`, one `BasePlugin`, load and unload, settings, `Switch`, `Selector`, `Input`, `EditText`, `Text`, `MenuItemData`, simple bulletins and a small import allowlist |
| Desktop JSON v1 | Existing JS `text.preview` function on manually selected message text. The old Python 3.11 JSON identifier stays unsupported. |

Message bubble, chat and profile menus open an action list for the selected
plugin. Global actions are in its settings. Only selecting the plugin menu
sends that context. Authorized `onNewMessage` listeners and exteraGram
`add_hook` registrations for new messages get snapshots from this account's
new regular text items. Service and verification code chats are excluded.
There is no history fetch. Text, IDs, sender, date and direction are available.
JS uses marked IDs. Python menu and send contexts use simple dialog IDs.

The two chat composers route typed commands beginning with `.`, `/` or `!`
through `interceptSendMessage` or `add_on_send_message_hook`. Handlers can
leave the command intact, return replacement text or cancel it. The host
rechecks the chat, reply and draft before applying the result. An error or
timeout leaves the draft in place. An explicit cancellation clears it.
There is no independent send operation. JS event delivery and command
interception require the corresponding declared grants. Python permissions
for these two hooks are inferred from their registrations and shown at review.

Unsupported features include JVM and Android objects, Xposed, raw RPC, DEX,
custom Android views, arbitrary native modules, pip requirements, background
timers, network and file APIs. Android engine packs and their signing keys
are separate from the bundled Desktop engine.

## Build and isolation

The [engine CMake file](../src/fork/plugins/engine/CMakeLists.txt) pins the
[QuickJS-ng amalgamation](https://github.com/quickjs-ng/quickjs/releases/tag/v0.19.0)
and [CPython embeddable distribution](https://www.python.org/downloads/release/python-31317/)
by SHA-256. The normal Windows x64 Telegram target builds the worker and
`entiny_engine.dll`. Ship the entire adjacent `plugin-engine` directory.
The first configure needs the pinned downloads. Set
`-DENTINY_BUNDLE_PLUGINS=OFF` to build a client with import only.

The client embeds a list of file hashes generated from the bundle. Sign any
binaries before generating this list. Changes after generation invalidate
the bundle. These hashes check consistency with the installed client.
They do not authenticate plugin authors or implement a signed update catalog.

Each activation stages a verified copy of the engine files in a temporary
directory for a fresh [Windows AppContainer](https://learn.microsoft.com/en-us/windows/win32/secauthz/implementing-an-appcontainer)
SID. Only the three standard handles are inherited. A Job Object limits
the worker to one process and 128 MiB. QuickJS gets a 32 MiB heap. CPython
uses isolated mode, a fixed module path, no site packages and no bundled
third-party extensions. The language adapters are compatibility layers.
Windows provides process isolation. Startup and event deadlines are 3 s
and 750 ms respectively. The queue has 32 slots, replies are capped at
128 KiB and settings at 32 KiB. Excess new-message events are skipped.
There is no fallback to an unconfined worker or a system interpreter.

## Verification

Run `node --test src/fork/plugins/engine/*.test.mjs` for synthetic Node,
QuickJS/Wasm and local Python fixtures. Run
`bun test tools/desktop-plugins/scan-patterns.test.js` for the risk patterns.
These checks do not exercise the native DLL or Telegram.

Before release, build on Windows x64 and use a fresh workdir. Validate the
default-off state, old selected records, replacement and removal, account
isolation, both composers, changed drafts, menu callbacks, shutdown and
settings persistence. Check that modified files, denied process attributes,
oversized replies, busy loops and crashes fail closed. Confirm denial of
network, profile files, clipboard and child process creation under Windows.
The native integration and sandbox have not yet been tested.

## In-app glossary (source only, not built or tested in the client)

Open **Settings > entinyGram > AI and translator > Translator > Glossary plugin**
and select **Choose JSON**. The client checks the local file independently of
the CLI. Review the identity labels and every pair before selecting **Apply**.
Try the [six-rule example](../tools/desktop-plugins/glossary.example.json).

Each account has one imported slot in its encrypted Vault. Only the validated
rules are retained, not the path or the package identity. Import replaces that
slot; confirmed **Remove** clears it. Neither action modifies the personal
glossary. On the same source term a personal rule wins; among overlapping terms
the longest match wins. Keep the JSON to restore a previous set of rules.

The separate **Translation glossary** switch is off by default. Import does not
enable it. Outgoing plain-text translation uses the rules locally, not an
incoming message hook or an executable plugin. Selecting a provider, translation
consent and the target language are independent of the package.

## Future work

Test the packaged worker on supported Windows versions. Remote catalog
verification, publisher trust, rollback protection and wider SDK coverage
remain separate from local execution.
