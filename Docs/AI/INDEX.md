# Task index

Read [AGENTS.md](../../AGENTS.md), then the relevant row.

| Task | Read | Starting point |
| --- | --- | --- |
| Build, dependencies, formats | [Development](DEVELOPMENT.md) | [CMake](../../SMS-AnvilleSampler/CMakeLists.txt) |
| Windows/macOS builds | [Platform builds](PLATFORM-BUILDS.md) | CI, native-host acceptance |
| Dev Container setup | [Development](DEVELOPMENT.md), [Testing](TESTING.md) | [Configuration](../../.devcontainer/devcontainer.json) |
| Tests, LV2 discovery, host/UI checks | [Testing](TESTING.md) | [Tests](../../SMS-AnvilleSampler/tests/) |
| Screenshots | [Images](DOC-IMAGES.md) | [Captures](../../SMS-AnvilleSampler/Docs/) |
| Engine, state, UI | [Plugin architecture](../../SMS-AnvilleSampler/Docs/ARCHITECTURE.md) | [Plugin source](../../SMS-AnvilleSampler/src/) |
| Startup preferences | [Preferences](LAYOUT-PREFERENCE.md) | Host precedence |
| Effects, resampling | [Mixing](MIXING.md), [Vintage](VINTAGE-FX.md)/[Chain](VINTAGE-CHAIN.md)/[Entropy](ENTROPY.md)/[Preamp](PREAMP.md), [guide](../../SMS-AnvilleSampler/Docs/VINTAGE.md), [Resampling](RESAMPLING.md), [Benchmarks](../../SMS-AnvilleSampler/Docs/RESAMPLING-BENCHMARKS.md) | [DSP](../../Common-Src/DSP/ColorEffects.hpp) |
| Sound detection | [Contract](SOUND-ANALYSIS.md), [guide](../../SMS-AnvilleSampler/Docs/SOUND-ANALYSIS.md) | [Analysis](../../Common-Src/Analysis/) |
| Shared DSP, codecs, geometry | [Common-Src map](../../Common-Src/README.md), [Auto-chop](AUTO-CHOP.md), [Spectrogram](SPECTROGRAM.md) | [Common-Src](../../Common-Src/) |
| Shared UI | [Common-UI map](../../Common-UI/README.md) | [Common-UI](../../Common-UI/) |
| Product direction | [Vision](../../SMS-AnvilleSampler/Docs/VISION.md) | Scope |
| Pad context menu and actions | [Context-menu design](PAD-CONTEXT-MENU.md), [Drag](PAD-QUICK-EDIT.md) | Action contract |
| Cut Point Editor | [Cut Point Editor](CHOP-EDITOR.md) | Three-pad cuts, preview, limitations |
| Pad storage, concurrency | [Storage handoff](PAD-STORAGE.md), [Main sample](MAIN-SAMPLE.md), [workflows](MAIN-SAMPLE-WORKFLOWS.md), [preview](MAIN-SAMPLE-PREVIEW.md), [UI](MAIN-SAMPLE-UI.md), [guide](../../SMS-AnvilleSampler/Docs/MAIN-SAMPLE.md) | [Engine](../../SMS-AnvilleSampler/src/core/SamplerEngine.hpp) |
| Pad WAV import/export, file drop | [WAV I/O design](PAD-WAV-IO.md), [File drop](FILE-DROP.md) | Formats, real-time boundary, dialogs |
| MIDI control | [Host integration](MIDI-CONTROL.md) | Automation, metadata |
| DPF host integration | [DPF VST3 constraints](DPF-VST3-CONSTRAINTS.md) | Offline mode, state, ports |
| Skins and artwork | [Skin guide](../../SMS-AnvilleSampler/Docs/SKINS.md), [Authoring](SKINS.md), [Additional skins](../../SMS-AnvilleSampler/additional-skins/README.md) | [Catalog](../../Common-UI/SkinCatalog.hpp), [Theme adapter](../../Common-UI/DPF/SkinTheme.hpp) |
| User-visible behavior | [Plugin guide](../../SMS-AnvilleSampler/README.md), [REAPER guide](../../SMS-AnvilleSampler/Docs/REAPER.md) | Verify source/tests |
| User mixing controls | [Mixing guide](../../SMS-AnvilleSampler/Docs/MIXING.md), [Choke](CHOKE-GROUPS.md), [Multi-out](MULTI-OUT.md) | Pad and global effects |
| User WAV workflow | [WAV file guide](../../SMS-AnvilleSampler/Docs/WAV-FILES.md) | Formats, Linux requirements |
| User cut-point workflow | [Adjust cut points](../../SMS-AnvilleSampler/Docs/CHOP-EDITOR.md) | Saving, cancellation, splits |
| Human overview/review | [README](../../README.md), [Architecture](../ARCHITECTURE.md) | Components and review |
| Contributions, doc maintenance | [Contributing](../../CONTRIBUTING.md) | [Doc checker](../../scripts/check_docs.py) |
| CI, release preparation | [Releasing](../RELEASING.md) | [Workflows](../../.github/workflows/) |
| Agent integration | [Development](DEVELOPMENT.md) | [Claude alias](../../CLAUDE.md), [Copilot adapter](../../.github/copilot-instructions.md) |

Index all owned Markdown except this index. Source maps are AI references.
