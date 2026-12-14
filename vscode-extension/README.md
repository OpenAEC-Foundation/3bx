# DynLex Language Support

Language support for the DynLex programming language in Visual Studio Code,
VSCodium, and other compatible editors.

## Features

- **Syntax Highlighting**: Server-driven semantic highlighting for DynLex code
- **Diagnostics**: Real-time error and warning reporting as you type
- **Go to Definition**: Navigate to variable and pattern definitions (F12 or Ctrl+Click)
- **Incremental Sync**: Efficient document synchronization on every keystroke

## Requirements

- Visual Studio Code 1.91 or newer, or a compatible editor
- A DynLex compiler. The extension offers to install the compiler when you open
  a DynLex file and it cannot find one.

## Install DynLex

**Install for me** downloads the compiler version matching the extension and
stores it in the editor’s user storage. **Install for all users** runs the
native installer and may request administrator approval. Both choices are
available on Windows and macOS. On Linux, system installation requires APT and
a running Polkit authentication agent. The Linux portable compiler still
requires the [system libraries listed in the DynLex setup guide](https://dynlex.com/).

Use **DynLex: Install DynLex** from the Command Palette to reopen the chooser.
The extension discovers installed compilers and remembers your chosen install
scope. Set `dynlex.server.path` to use a compiler required by your project.
A relative setting resolves from the workspace folder.

## Extension Settings

This extension contributes the following settings:

- `dynlex.server.host`: Host for an externally managed TCP language server
- `dynlex.server.port`: Port for an externally managed TCP language server (default: 5007)
- `dynlex.server.path`: Custom path to the dynlex executable (leave empty to use the default resolution)
- `dynlex.server.flags`: Additional flags passed to the managed DynLex language server process
- `dynlex.server.useExternal`: Connect to an already-running DynLex language server instead of spawning one

Managed language servers use stdio and are isolated per VS Code window. Host and port settings apply only when
`dynlex.server.useExternal` is enabled.

## Commands

**Explorer → Libraries → +** opens the library picker. Search the catalog, add a
Git repository or SDK archive URL, or browse a local library folder. Choose an
import name such as `ui`, then use `import ui/native.dl` in your application.
Library context menus offer Update, Remove and View Documentation. **Restore
Libraries** recreates the installed files from `dynlex.lock`. Ctrl+. on a missing
library import offers the same Add Library flow. Open your application folder;
there is no need to work inside a library checkout.

- **DynLex: Install DynLex** opens the compiler installer.
- **DynLex: Restart Language Server** restarts the language server.

## Token Types

The extension provides semantic highlighting for the following token types:

- `function` - Function patterns
- `section` - Section patterns
- `variable` - Variables (with `definition` modifier for definitions)
- `comment` - Comments
- `patternDefinition` - Pattern definitions (with `definition` modifier)
- `number` - Numeric literals
- `string` - String literals
- `intrinsic` - Built-in intrinsic functions
- `type` - Type references
- `keyword` - Language keywords

## Troubleshooting

If the language server fails to start:

1. Check the Output panel (View > Output) and select "DynLex Language Server"
2. Verify that `dynlex` is built and accessible at the configured path
3. When using external mode, ensure the configured DynLex server is listening on the configured host and port

## Building from Source

```bash
cd vscode-extension
npm ci
npm run lint
npm test
```

To test the extension, press F5 in VS Code to launch an Extension Development Host.

From the repository root, `./build/dynlex 'run scripts/generate_logo_assets.dl'` regenerates both extension icons from `resources/branding/dynlex-icon.svg`. The PNG renderer uses GdkPixbuf with its SVG loader.

## Extension Debug Workspaces (Repo)

- `.vscode/lsp-managed.code-workspace`: managed mode (`dynlex.server.useExternal=false`). Use this for normal extension development.
- `.vscode/lsp-debug.code-workspace`: external mode (`dynlex.server.useExternal=true`, `localhost:5008`). Use this when the LSP server is started separately (for C++ debugging).
- `.vscode/launch.json` contains explicit extension host launch configs for both modes.
- `Extension + C++ Debugger` uses a compound-level prep task (`prepare external lsp debug`) and no-prep child debug configs so build runs once and failures stop the whole compound launch.
