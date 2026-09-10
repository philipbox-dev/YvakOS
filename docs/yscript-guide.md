# YScript - Language Guide (YvakOS)

YScript is a small, Python-like scripting language built into YvakOS. Source
files use the `.ys` extension and compile to bytecode executed by a stack VM in
the kernel.

> **Numbers.** The kernel is built without SSE, so there are no hardware
> doubles. YScript uses **exact 64-bit integers** for `int` (ideal for
> pointers, `uint32`, bitwise work and syscalls) and **fixed-point 16.16**
> values for `float` (simple decimals like `3.14`).

## Running

From the terminal:

| Command            | Effect                                  |
|--------------------|-----------------------------------------|
| `check <file.ys>`  | check syntax only                       |
| `build <file.ys>`  | compile to bytecode, report size        |
| `run <file.ys>`    | run the program                         |
| `ide [file.ys]`    | open the editor (YvakIDE)               |

Top-level code runs directly - no `main()` required (like Python).

## Syntax

Indentation defines blocks (the editor's **Tab** inserts one indent that a
single **Backspace** removes; **Enter** keeps the current indentation).
`#` starts a comment to end of line.

```python
x = 5                 # variable
name = "world"
print("hello", name)  # -> hello world
```

### Control flow

```python
if x > 0:
    print("positive")
elif x == 0:
    print("zero")
else:
    print("negative")

i = 0
while i < 5:
    print(i)
    i = i + 1
    if i == 3:
        break          # also: continue

for x in range(1, 5):
    print(x)
```

### Functions

```python
def add(a, b):
    return a + b

print(add(2, 3))       # -> 5
```

Recursion is supported:

```python
def factorial(n):
    if n <= 1:
        return 1
    return n * factorial(n - 1)
```

### Lists

```python
xs = [10, 20, 30]
print(xs[0], len(xs))  # -> 10 3
append(xs, 40)
xs[1] = 99
for v in xs:
    print(v)
```

### Structs

```python
struct Point:
    x
    y

struct Rect:
    pos      # fields can hold any value, including other structs
    w
    h

def area(r):
    return r.w * r.h

p = Point(10, 20)
print(p, p.x)        # -> Point(x=10, y=20) 10
p.x = 99             # field assignment

r = Rect(Point(0, 0), 40, 5)
print(area(r), r.pos.x)   # nested field access
```

Constructors take fields positionally; omitted trailing fields default to
`None`. Structs are reference types (like lists) - assigning one to another
name shares the same instance.

## Operators

| Group      | Operators                         | Notes                                   |
|------------|-----------------------------------|-----------------------------------------|
| arithmetic | `+ - * / %`                       | `/` is integer division when both are ints |
| comparison | `== != < > <= >=`                 |                                         |
| logic      | `and or not`                      | short-circuit                           |
| bitwise    | `& \| ^ ~ << >>`                  | integers only                           |
| literals   | `0xFF`, `3.14`, `"str"`, `True/False/None` |                                 |

## Built-in functions

`print`, `len`, `str`, `int`, `float`, `bool`, `abs`,
`range(n)` / `range(a,b)` / `range(a,b,step)`, `append(list, x)`,
`chr(n)`, `ord(s)`, `input()`.

> `input()` currently returns `""` - interactive input arrives with the system
> library phase (it needs the VM to yield cooperatively).

## System library

### Memory (pointers)

```python
p = alloc(64)        # returns an address (integer)
poke32(p, 12345)     # also poke8 / poke16
print(peek32(p))     # -> 12345 ; also peek8 / peek16
free(p)
```

Reads/writes are bounds-checked against live allocations, so a stray address
raises `runtime error: invalid memory read/write` instead of corrupting the OS.

### Files (ramfs, saved to the YVAK partition)

```python
write_file("/note.txt", "hello\n")
text = read_file("/note.txt")

h = open("/log.txt", "a")   # "r" read, "w" truncate, "a" append
write(h, "line\n")
close(h)
```

### Time / timers

```python
print(ticks(), uptime())    # PIT ticks; seconds since boot
sleep(200)                  # milliseconds (busy-wait for now)
```

### Graphics window

```python
window("My App", 400, 300)
gfx_clear(0x101828)
gfx_rect(20, 40, 100, 60, rgb(80, 160, 220))
gfx_line(0, 0, 400, 300, 0xFFCC00)
gfx_text(20, 130, "Hello!", 0xFFFFFF)
gfx_flush()                 # show what was drawn
```

Colors are `0xRRGGBB` or `rgb(r, g, b)`. The program draws into a window shown
on the desktop (a taskbar entry named **YScript**).

### Interactive (live execution)

Programs run **live** on a cooperative stepper, so the desktop stays responsive
while a program animates or waits for input. Press **Esc** to stop a running
program (or close its window).

```python
# animation - the desktop keeps running
window("Demo", 400, 300)
x = 0
while True:
    gfx_clear(0x101828)
    gfx_rect(x, 130, 40, 40, rgb(80, 200, 160))
    gfx_flush()
    x = (x + 4) % 360
    sleep(16)

# input from the terminal
name = input("What is your name? ")
print("Hello,", name)

# non-blocking window events
ev = poll_event()          # None, or [type, a, b]; type 1 = key (a = char code)
```

Demos: `run /animate.ys`, `run /ask.ys`.

### Raw syscalls

```python
syscall(1)          # ticks
syscall(2)          # uptime seconds
syscall(3, 100)     # sleep 100 ms
syscall(4, 64)      # alloc 64 bytes -> address
syscall(5, addr)    # free
```

Try the demos: `run /graphics.ys` and `run /files.ys`.

## Roadmap (later phases)

- **Typed integers** (`uint32`, `u8`) and richer pointer types (pointers already
  work today as integer addresses via `alloc`/`peek`/`poke`).
- **Executables:** `build` producing a program the OS launches from the Start
  menu as its own window or terminal utility.
- **`thread_spawn`** for concurrent tasks within one program.

## Errors

The checker reports the first error with a line number, e.g.
`line 4: error: expected ':'`. Runtime problems print
`runtime error: ...` (division by zero, index out of range, infinite loop
watchdog, etc.) instead of crashing the OS.
