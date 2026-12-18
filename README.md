# Ted

A minimal, line-oriented terminal text editor in a single C file. It uses
plain POSIX terminal I/O and has no dependencies: no ncurses, no alternate
screen buffer.

## Name

`ted` is `ed` - the classic GNU line editor - with a `t` for terminal:
ed, but for your terminal.

## Build

    make

You need a C99 compiler and a POSIX system (Linux, the BSDs or macOS).

    make test     # run the test suite
    make debug    # build ted-debug with ASan and UBSan

## Install

To run `ted` from any directory, install it into `/usr/local/bin`. This
needs root, so use `sudo` (or `doas` on systems that have it instead):

    sudo make install

    doas make install

To install without root:

    make install PREFIX=$HOME/.local

Then make sure `$HOME/.local/bin` is on your `PATH`.

`make uninstall` removes the installed binary.

## Usage

    ted
    ted notes.txt

Without a file name, ted asks for one with `file: `.

## Keys

| Key | Action |
| --- | --- |
| `ctrl-s` | save |
| `ctrl-x` | exit |
| `ctrl-f` | find |
| `ctrl-k` | cut line |
| `ctrl-u` | paste |
| `ctrl-z` | undo |
| `ctrl-y` | redo |
| `ctrl-l` | redraw |
| `ctrl-h` | help |

Arrow keys move the cursor, `home`/`end` jump to the line edges, `pgup`/`pgdn`
move a page, backspace and delete remove text, and `esc` closes prompts and
help. `ctrl-f` keeps the last query: pressing enter again finds the next
match, wrapping at the end of the file.

The view scrolls when the file is taller than the terminal. Non-empty lines
get a dim line number in a left gutter; blank lines, wrapped continuation
rows, and the `~` rows past the end of the file stay unnumbered. The bottom
line shows the file name, `[+]` when there are unsaved changes, and the
cursor position. Prompts and messages appear on the bottom line. If the
process is stopped with `SIGTSTP`, it restores the terminal and redraws when
resumed.

## License

MIT. See `LICENSE`.
