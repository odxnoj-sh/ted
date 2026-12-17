# ted

a minimal line-oriented terminal text editor in a single C file. it uses
plain POSIX terminal i/o, no dependencies, no full-screen ui.

## build

    make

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
