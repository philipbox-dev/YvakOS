# YvakCC - a C-subset compiler for YvakOS

YvakCC is the second language on YvakOS, alongside [YScript](yscript-guide.md).
It lives in `kernel/src/lang/cc.{hpp,cpp}` and takes a fundamentally different
approach: instead of compiling to bytecode for a stack VM, it compiles a small
subset of C **directly to x86-64 machine code**, in one pass, inside the
kernel. There is no host toolchain involved and no intermediate bytecode -
the output is a flat binary handed straight to `process::launch()`, the same
entry point used by every ring-3 app shipped with the OS (host-built ones
included). Source files use the `.c` extension.

This is v0.1 - a small, deliberately restricted language meant to grow in
stages (see the plan at the top of `cc.hpp`). Treat it as an early,
hand-written backend for small self-contained demos, not a general-purpose C
compiler.

## Why it exists

YScript's VM interprets bytecode. YvakCC exists to explore the other end of
the spectrum: emitting real machine code from inside the kernel and running
it natively in ring 3. The generated code is **position-independent by
construction** - only RIP-relative `lea` for data and `rel32` for
calls/jumps are ever emitted - because `process::launch()` may copy the
binary to a different base address per slot (see `apps/process.cpp`,
`Slot::base = 0x10000000 + i * 0x08000000`).

## Using it

YvakCC is driven entirely through **YvakIDE** - there is no
`check`/`build`/`run <file.c>` shell command like YScript has for `.ys`.

1. Open a `.c` file from **Files** (double-clicking routes it straight to
   YvakIDE with the language already set), or run `ide <file.c>` from the
   terminal (also auto-detects the extension).
2. If you're starting from a new/blank IDE buffer, use the menu item
   **"Language: YScript/C"** (or the equivalent toolbar action) to switch the
   editor to C - it defaults to YScript, and **Check**/**Run** always use
   whichever language is currently selected in the status bar.
3. **Check** compiles without launching (errors go to the console - this is
   the same code path as Run, it just discards the output buffer).
4. **Run** compiles and calls `process::launch()`, opening the program as a
   window exactly like any other ring-3 app.

There's also a debug shell command, `cc` (alias `си`), that compiles and
runs a fixed built-in demo program - useful for a quick sanity check that
the compiler itself still works, but it ignores any file arguments.

## Program shape

A YvakCC source file is one or more function declarations - nothing may
appear at file scope outside a `func`. `main()` (no parameters) is required:

```c
func main() {
    print("hi");
    exit();
}
```

Functions take 0-4 parameters, always typed `int`, and may call any other
function in the file regardless of declaration order - a pre-pass
(`collectSignatures`) scans all signatures before code generation, so
forward references and recursion both just work, each call getting its own
stack frame:

```c
func factorial(int n) {
    if (n <= 1) { return 1; }
    return n * factorial(n - 1);
}
```

## Types and variables

The only type is a 64-bit integer (`int`). There is **no** float, char,
string type, array, struct, pointer, or global variable. Locals must be
declared with an initializer, and - unlike real C - are **not
block-scoped**: a variable declared inside an `if`/`while` body stays live
for the rest of the enclosing function, because all locals share one flat
16-slot frame (`kMaxLocals = 16`, offsets must fit in `disp8`).

```c
int x = 5;   // ok
int y;       // error: v0.1 requires '= value'
x = x + 1;   // assignment to an existing local
```

Limits: up to 16 locals (including parameters) per function, up to 16
functions per program, up to 8 arguments per call, up to 4 parameters per
function.

## Statements

| Form | Notes |
|---|---|
| `int x = expr;` | declare + initialize |
| `x = expr;` | assign to an existing local |
| `name(args);` | call as a statement |
| `if (expr) { .. } else { .. }` | `else` branch optional |
| `while (expr) { .. }` | no `for`, no `break`/`continue` |
| `return [expr];` | value optional |

## Expressions

```
literals   123        decimal
           0xFF        hex (upper or lower case digits)
unary      -x   !x
binary     * / %   + -   < > <= >=   == !=   &&   ||
grouping   ( expr )
```

`&&` and `||` short-circuit. `/` and `%` are signed integer division and
remainder. There is no `++`/`--`/`+=`, no ternary `?:`, no comma operator,
and calls are only valid as primary expressions (`name(args)`).

## Strings

String literals (`"..."`) exist **only** as direct arguments to `print()`
and `text()` (see below) - there are no string variables, no concatenation,
and no number→string conversion. To display a computed value, draw it (a
`rect()` bar sized by the value, for instance) instead of trying to print
it. Escapes: `\n \t \" \\`.

## Built-in calls (syscall intrinsics)

These are the only callable names besides functions you define yourself -
`genCallCommon` in `cc.cpp` checks this list before falling back to
user-defined functions:

| Call | Syscall # | Effect |
|---|---|---|
| `exit()` | 0 | terminate the program |
| `print("text")` | 1 | write to the terminal/IDE console (literal only) |
| `getpid()` | 2 | current process id (in the return value) |
| `clear(color)` | 11 | fill the program's window |
| `rect(x, y, w, h, color)` | 12 | filled rectangle |
| `text(x, y, "str", color)` | 13 | draw text - `str` **must** be a literal |
| `pixel(x, y, color)` | 14 | single pixel |
| `flush()` | 15 | present the window's canvas |
| `wait()` | 21 | yield ~one timer tick (~10ms) |

Colors are `0xRRGGBB`. The program window canvas is `640×400`
(`process::CW/CH`) - draws outside that area are simply clipped.

A program that opens a window should call `flush()` after drawing, then
loop on `wait()` to stay on screen - if `main()` returns right away the
window closes immediately (`onExit()` tears the slot down). See
`/hello.c` for the pattern.

## What's not there yet

`for` loops, `break`/`continue`, arrays, structs, pointers, floats, string
values, globals, block scoping, any type other than `int`, a shell-level
`check`/`build`/`run` for `.c` files, and icons/Start-menu entries for
compiled binaries. All future work - see the staged plan comment at the top
of `cc.hpp`.

## Demos

Two demo programs ship on the filesystem (installed by
`ramfs::installSystemFiles()`, same mechanism as the YScript demos):

- **`/hello.c`** - clears the window, draws a frame, prints a heading with
  `text()`, and draws a row of bars with `rect()` in a `while` loop. Shows
  the minimal window/draw/flush/wait/exit shape.
- **`/calc.c`** - computes `factorial(1..6)` recursively and renders the
  results as a bar chart (color alternated via a second helper function and
  `%`), demonstrating user functions, recursion, `if`/`else`, and comparison
  operators.

Open either with `ide /hello.c` or `ide /calc.c`, switch the IDE to C if it
isn't already, and press **Run**.

An in-OS copy of this reference is installed as `/docs-yvakcc.txt`
(`cat /docs-yvakcc.txt`); a short pointer to it is also appended to
`/GUIDE.txt`.
