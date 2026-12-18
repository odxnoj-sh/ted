# Ted

```
1   _                _
2  | |_    ___    __| |
3  | __|  / _ \  / _` |
4  | |_  |  __/ | (_| |
5   \__|  \___|  \__,_|

~
~
```

A small terminal text editor in one C file. It uses plain POSIX terminal
I/O, so there is no ncurses and no alternate screen to deal with.

The name is `ed` with a `t` for terminal: ed, but for your terminal.

## Build

    make

Needs a C99 compiler and a POSIX system (Linux, the BSDs or macOS).

    make test
    make debug

`make debug` builds `ted-debug` with ASan and UBSan.

## Install

Installs to `/usr/local/bin`, so it needs root. Use `sudo` (or `doas` if
your system has it):

    sudo make install

    doas make install

Don't want root? Install under your home directory instead:

    make install PREFIX=$HOME/.local

Then make sure `$HOME/.local/bin` is in your `PATH`. `make uninstall`
removes the binary.

## Usage

    ted
    ted notes.txt

With no file argument, `ted` asks for one with `file: `.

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

## License

MIT. See `LICENSE`.
