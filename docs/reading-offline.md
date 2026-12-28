# Read the Nuski guides offline

[Shadow Wiki](https://github.com/cyberfracture/shadow-wiki) is an optional native reader built with Nuski. The Markdown files in this checkout are the source of the handbook. You can still read and edit them with your usual tools.

## Open the handbook

Install the reader following its [build instructions](https://github.com/cyberfracture/shadow-wiki#build). From the Nuski checkout run

```sh
shadow-wiki --project .
```

Open **First window** for the [application guide](application.md). Press **Ctrl+K**, search for `DocumentView` and follow the results into [desktop foundations](desktop-foundations.md). Use **Ctrl+F** to find text on a page. The primary shortcut key is Command on macOS. Use **Source** to open the Markdown in an editor.

## Add a guide

Save a titled Markdown page under `docs/`. The reader picks up new files and edits while it is open. Include ordinary relative links to related guides and use a unique heading for each section. The optional [.shadow-wiki.json](../.shadow-wiki.json) file controls the landing page and categories. Update it only if the reading paths change.

Run `shadow-wiki --project . --check` to inspect links and headings. This command is independent of the [Nuski build and test suite](testing.md). The reader is never linked into the framework or required by SDK consumers.
