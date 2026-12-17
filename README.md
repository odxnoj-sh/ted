# ted

A minimal, line-oriented terminal text editor in a single C file. It uses
plain POSIX terminal I/O and has no dependencies: no ncurses, no
full-screen UI.

## Name

`ted` is `ed` - the classic GNU line editor - with a `t` for terminal:
ed, but for your terminal.

## Build

    make

You need a C99 compiler and a POSIX system (Linux, the BSDs or macOS).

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
| `ctrl-h` | help |

Arrow keys move the cursor, backspace and delete remove text, and `esc`
closes prompts and help. Exiting with unsaved changes asks
`save changes? [y/n]`.
