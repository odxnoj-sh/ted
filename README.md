# ted

a minimal line-oriented terminal text editor in a single C file. it uses
plain POSIX terminal i/o, no dependencies, no full-screen ui.

## name

a fun fact: `ted` is `ed`, the classic gnu line editor, with a `t` for
terminal. ed, but for your terminal.

## build

    make

## install

to run it as `ted` from any directory, put the binary on your `PATH`:

    make install

this copies it to `/usr/local/bin/ted` (may need `sudo`). to install
elsewhere:

    make install PREFIX=$HOME/.local

`$HOME/.local/bin` is on `PATH` on most systems; `make uninstall` removes it.

## run

    ./ted
    ./ted notes.txt

without a file name ted asks for one with `file: `.

## keys

    ctrl-s  save
    ctrl-x  exit
    ctrl-f  find
    ctrl-k  cut line
    ctrl-u  paste
    ctrl-h  help

arrow keys move the cursor, backspace and delete remove text, esc closes
prompts and help. exiting with unsaved changes asks `save changes? [y/n]`.
