# NovaC

Interpreted language engine in C++20. Custom syntax, bit-exact types, and memory currently being integrated.

## Getting Started

```sh
make
./bin/novac examples/exemple.nc
make test
```

All demonstration language definitions and callbacks are in `app/main.cpp`.
The `examples/` directory contains only `exemple.nc`, the input program for
an AST-free interpreter with variables, assignments, arithmetic, conditions,
blocks and loops. The program is parsed completely before execution and the
final variable values are displayed (`total = 42`, `x = 5`). This is a demo,
not the future NovaC Standard grammar.

The historical Atomic, Essentials, Types and Memory demonstration is retained
in the same `app/main.cpp`. Its original input is a regression fixture:

```sh
make legacy-demo
```