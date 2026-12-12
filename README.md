
# Reduct

<br>
<div align="center">
    <a href="https://github.com/KaiNorberg/Reduct/issues">
      <img src="https://img.shields.io/github/issues/KaiNorberg/Reduct">
    </a>
    <a href="https://github.com/KaiNorberg/Reduct/stargazers">
      <img src="https://img.shields.io/github/stars/KaiNorberg/Reduct">
    </a>
    <a href="https://kainorberg.github.io/Reduct/html/index.html">
      <img src="https://img.shields.io/badge/docs-Doxygen-blue">
    </a>
    <a href="https://github.com/KaiNorberg/Reduct/blob/main/LICENSE">
      <img src="https://img.shields.io/github/license/KaiNorberg/Reduct">
    </a>
    <a href="https://github.com/KaiNorberg/Reduct/actions/workflows/test.yml">
        <img src="https://github.com/KaiNorberg/Reduct/actions/workflows/test.yml/badge.svg" alt="Test"/>
    </a>
    <a href="https://github.com/KaiNorberg/Reduct/releases">
      <img src="https://img.shields.io/github/v/release/KaiNorberg/Reduct">
    </a>
    <br>
</div>
<br>

Reduct is a functional, immutable, S-expression based configuration and scripting language featuring automatic parallelization and an RVSDG inspired IR. It aims to combine the flexibility of a Lisp with the ease-of-use and performance of a language like Lua.

## Setup

You can download pre-built binaries from the [Releases](https://github.com/KaiNorberg/Reduct/releases) page.

Alternatively, you can build Reduct from source:

```bash
git clone https://github.com/KaiNorberg/Reduct.git
cd Reduct
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

To install write:

```bash
cmake --install build # if that fails: sudo cmake --install build
```

## Tools

### Command Line Interface (CLI)

A simple CLI tool is provided to evaluate Reduct files or expressions directly from the terminal.

```bash
reduct my_file.rdt                 # evaluate a file and print the result
reduct -e "(+ 1 2 3)"              # evaluate an expression
echo "(+ 1 2)" | reduct -          # evaluate standard input
reduct -d my_file.rdt              # output the compiled bytecode
reduct -p my_file.rdt              # output the parsed program
reduct --ir graph.dot my_file.rdt  # output the optimized IR graph
reduct -s my_file.rdt              # silent mode, wont output the result of the evaluation
reduct -t my_file.rdt              # report how long parsing, compiling and evaluation took
reduct -O0 -e "(+ 1 2)"            # evaluate without optimizing
reduct -I lib my_file.rdt          # add a directory to the module search path
reduct my_file.rdt one two         # the program sees {(args!) == ("one" "two")}
```

Run `reduct -h` for the full list of options.

### Visual Studio Code

A syntax highlighting extension for Visual Studio Code can be found at `tools/reduct-vscode/`.

The extension can be found on the [marketplace](https://marketplace.visualstudio.com/items?itemName=KaiNorberg.reduct).

Alternatively, to install it manually, copy the `tools/reduct-vscode/` directory to `%USERPROFILE%\.vscode\extensions\` if you're on Windows or `~/.vscode/extensions/` if you're on macOS/Linux.

Finally, restart Visual Studio Code.

## Introduction

Within Reduct, every expression is made up of strings, numbers, or lists, where a string is a sequence of characters, a number is
a double, and a list is a sequence of expressions enclosed in parentheses.

For example:

```lisp
("a1" "b2" 3.14 ("4c" 5678)) // A list of two strings, a number, and a list.
```

The tree structure that this creates is referred to as an Abstract Syntax Tree (AST), and for some use cases, that will be enough.

The evaluation of an AST is an optional part of the language. Evaluated values may also be the constants `true`,
`false` and `none`, which are described in [Truthiness](#truthiness).

### Evaluation

Evaluation is the process of recursively reducing an AST into another, simpler, AST, much like how mathematical expressions are reduced to their final values.

For example:

```lisp
(+ 1 2) // Evaluates to 3
(* 3 4) // Evaluates to 12
```

> Note that the top level expression is implicitly a `do` block, with the last evaluation being returned.

### Strings

Strings are sequences of characters, and they hold text and nothing else. A symbol such as `my-variable` is a string, and
so is a quoted literal such as `"hello"`; both are text, and a symbol is simply text that names something.

```lisp
"This is a string"
(quote my-variable) // Also a string
```

Quoting decides whether text is read literally or as the name of something, but it does not decide what a string is.

### Numbers

Numbers are written unquoted, for example `12345` is a number, while `"12345"` is a string, and the two are never equal.

```lisp
12345 // A number
"12345" // Text, not a number
(number "12345") // Reads text as a number
(format "{}" 12345) // Writes a number as text
```

There are no separate integers and floats, every number is a double.

> There used to be a separate integer type however since Reduct uses NaN boxing, we can actually store a larger equivalent integer value in a double, up to 54 bits, while only having 48 bits available as the payload in a NaN boxed double.

### Callables

There are three callable types: intrinsics, natives, and lambdas. Lambdas are defined in Reduct, natives are defined in C, and intrinsics are handled by the bytecode compiler.

```lisp
(lambda (n) {n * n}) // A lambda that squares its argument.
```

To call a callable, use it as the first item in a list:

```lisp
((lambda (n) {n * n}) 5) // Evaluates to 25
```

Note that a list will be considered to be a function call if the first element is a callable, this rule applies recursively.

For example:

```lisp
(def func (lambda (a b) (lambda (c) (+ a b c))))

(func 1 2) // Function call.
(1 func 2) // Not a function call.
((func 1 2) 3) // Both the inner and outer lists are function calls.
((1 func 2) 3) // Neither lists are function calls.
```

### Hello World

We should now know enough to write a basic "Hello World" script.

An obvious way to write "Hello World" in Reduct might look like:

```lisp
(println! (world!) "Hello, World!")
```

However, since Reduct is all about reduction, it could be even simpler. We could simply write:

```lisp
"Hello, World!"
```

Which will, of course, evaluate to `Hello, World!`.

For more examples, see the `bench/` and `tests/` directories.

> Note that if any errors occur, it may be possible to get additional debugging information by running the code with optimizations disabled (using the `-O0` argument).

## Motivation

Reduct aims to provide a series of potential advantages over existing languages.

### Immutability

Functional languages often emphasize immutability in order to improve debuggability and inspectability. In effect, immutability allows us to know exactly what some code will do, regardless of where it was called or what other parts of the program are doing.

### Performance

Reduct utilizes a register-based VM and many other techniques to improve performance, allowing it to outperform even Lua (though not the JIT version obviously, maybe one day...), in some benchmarks.

See [Benchmarks](#benchmarks) for more information.

### Lisps and Readability

Lisps, which Reduct takes heavy inspiration from, are generally agreed to be a very powerful style of language and yet are frequently criticized for their poor readability.

The most often blamed source of this poor readability is the sheer volume of parentheses.

Reduct makes the argument that most of these complaints are due to nesting, not parentheses; that it can be solved via infix notation, banning `let` style functions and a more modern style guide.

Included are three examples of a basic program written in common Lisp, C and Reduct.

#### Lisp

```lisp
(let* ((x 10)
         (y 20)
         (z (+ x y)))
  (* z 2))
```

#### C

```c
int main()
{
    int x = 10;
    int y = 20;
    int z = x + y;
    return z * 2;
}
```

#### Reduct

```lisp
(do
    (def x 10)
    (def y 20)
    (def z {x + y})
    {z * 2}
)
```

Note how Reduct avoids spreading out the context required to understand a line. For example, the `(z (+ x y)))` Lisp line could be confused for a function call.

Additionally, the infix notation provides familiarity that, while not making a great difference in a trivial example, could improve the readability and most importantly editability of a non-trival example (`{i >= max-iter or zr * zr + zi * zi > 4.0}`).

### Flexibility

Since code and data are represented using the same structures, Reduct can be used for practically anything.

One of Reducts original intended use cases was for a C UI library, where it would act as both the markup and scripting language, almost like a combination of HTML, CSS and JavaScript.

Included is an example of what that might look like:

```lisp
(def my-color (lambda ()
    (if {(uptime!) % 1000 < 500}
        "red"
        "blue"
    )
))  

("button"
    ("label" "Click me!")
    ("on-click" (lambda () (println! (world!) "Button clicked!")))
    ("style" (
        ("color" (my-color))
        ("width" 100)
        ("height" 50)
    ))
)
```

> Note that since the "button" list is last, it is what will be returned from the script.

Despite that original use case, Reduct can just as easily be utilized for scripting, configuration, or even as a general-purpose embedded language.

## Syntax Sugar

The parser can apply several possible transformations before any code or data is evaluated.

### Comments

Comments are ignored by the parser and can be used to document your code.

```lisp
// This is a line comment.

/*
    This is a
    block comment.
*/
```

### Association Lists

The parser provides syntax sugar around the `get-in` native such that any symbol followed by a `.` and another string or list (e.g., `a.b`) will be expanded into a `get-in` call.

For example:

```lisp
(def data (("a" 1) ("b" 2) ("c" (("d" 3)))))

data.a // (get-in data "a") -> 1
data.(nth "ab" 1) // (get-in data (nth "ab" 1)) -> 2
data.c.d // (get-in data ("c" "d")) -> 3
```

> This feature primarily exists to make the `import` native easier to use.

### Infix Expressions

Infix expressions provide a more convenient way to write certain expressions, particularly mathematical or logical expressions.

To write an infix expression, use curly braces.

For example:

```lisp
{1 + 2 * 3} // (+ 1 (* 2 3))
{2 * (my-func 1 2)} // (* 2 (my-func 1 2))
{not (my-func2 data) or {count > 10}} // (or (not (my-func2 data)) (> count 10))
```

When the parser encounters an infix expression it will expand it into a normal expression, using the following rules:

1. Operators are grouped based on their precedence, which is decided by their suffix. For example, `*` and `/` have higher precedence than `+` and `-`. The same applies to `abc*` and `abc+`.
2. Operators with the same precedence are evaluated from left to right.
3. If an expression is wrapped in another infix expression, it is treated as a single unit and its precedence is ignored (e.g., `{{1 + 2} * 3}`).
4. Lists within an infix expression are treated as usual.
5. If an infix expression contains only a single item, it is treated as that item (e.g., `{1}` becomes `1`).

The following table lists the supported suffixes:

| Precedence | Suffixes |
| --- | --- |
| 7 | `not`, unary `-` |
| 6 | `*`, `/`, `%` |
| 5 | `+`, `-` |
| 4 | `<<`, `>>` |
| 3 | `&`, `\|`, `^` |
| 2 | `==`, `!=`, `<`, `<=`, `>`, `>=` |
| 1 | `and` |
| 0 | `or` |

Since the precedence is based upon a functions suffix, custom functions can easily and predicably be handled by infix expressions.

For example:

```lisp
(def abc+ (lambda (a b) (+ a b)))
(def abc* (lambda (a b) (* a b)))

{1 abc+ 2 abc* 3} // (abc+ 1 (abc* 2 3)) -> 7
```

This system can also be used to implement more complex logic, such as emulating operator overloading:

```lisp
(def vec2 (lambda (x y)    
    (list
        ("x" x)
        ("y" y)
    )
))

(def vec2+ (lambda (a b)
    (vec2 {a.x + b.x} {a.y + b.y})
))

(def v1 (vec2 1 2))
(def v2 (vec2 3 4))

{v1 vec2+ v2} // (vec2+ v1 v2) -> (("x" 4) ("y" 6))
```

## Truthiness

`false` and `none` are the only falsy values. Every other value is truthy, including the empty list `()`, the empty string `""` and the number `0`.

For example:

```lisp
(if () "truthy" "falsy") // Evaluates to "truthy"
(if 0 "truthy" "falsy") // Evaluates to "truthy"
(if "" "truthy" "falsy") // Evaluates to "truthy"
(if 1 "truthy" "falsy") // Evaluates to "truthy"
(if false "truthy" "falsy") // Evaluates to "falsy"
(if none "truthy" "falsy") // Evaluates to "falsy"
(if true "truthy" "falsy") // Evaluates to "truthy"
```

> The existence of both `false` and `none` is intended to alleviate uncertainty regarding the absence of an item. If we had only one value, such as `nil` to specify both false and absence, then if we attempted to retrieve a value that was storing `nil` it would be impossible to know if the value was absent or present and storing `nil`. As such, `none` should always be used to indicate absence and `false` to indicate "not true".

## Ordering

Reduct defines a total ordering for all possible items. This is used by comparison intrinsics and natives like `<` or `sort`.

The ordering of types is defined as:

```plaintext
number < string < list < lambda < native < true < false < none
```

The following rules apply:

- **number:** Compared by numeric value, a greater value is considered larger.
- **string:** Compared lexicographically by their ASCII characters, or by their length if one is a prefix of the other.
- **list:** Compared item by item. A list is considered "less than" another if its first non-equal item is lesser than the other list's first non-equal item, or by their length if one is a prefix of the other.
- **native:** Compared lexicographically by their name. A native without a name sorts after every named native, and is ordered by the function it calls.
- **true, false, none:** Ordered `true < false < none` and after every other type.

Lambdas are not data, sort between lists and natives, and compare by identity.

For example, all following expressions are true:

```lisp
(< 1 2)
(< 1 2.5)
(< "apple" "banana")
(< "apple" "apples")
(< (1 2) (1 3))
(< (1 2) (1 2 3))
(< print! println!)
(< "zebra" println!)
```

## Locals

Locals are defined using the `def` intrinsic and can be accessed using their names. Just like everything else, locals are immutable and as such there is no `set` or similar intrinsic.

As an example, locals can be used to create a more traditional "function definition" by defining a variable as a lambda:

```lisp
(def add (lambda (a b) (+ a b)))

(add 1 2) // Evaluates to 3
```

## Side Effects

Reduct avoids side effects and can generally be considered a pure and "lazy" language. This means that any operation is assumed to have the same result given the same arguments and that a operation is not executed until its result is needed, if its result is never needed, it is never executed.

For edge cases where some form of side effects are required, state threading is utilized where we explicitly pass some state as an argument to our functions, and return the new state. In practice, the "new state" might just be some meaningless value, but the fact that we have to return it and pass it around forces us, and the compiler, to acknowledge the side effect.

For example, to print a set of messages, we could write:

```lisp
(-> (world!)
    (print! "Hello,")
    (print! "World!")
) 
/// Expands to:
(print! (print! (world!) "Hello,") "World!")
```

The `world!` function just returns a dummy value, but since we "thread" it through the `print!` calls, we can be sure that they will be executed in the correct order.

A function that reads is written the same way, except that it returns what it read, and that value is what the next step is given. A call that is handed the same value as another call is the same call, so a value that is not threaded forward is not ordered against anything else and may be evaluated once.

> Note that any function ending in "!" will never be folded by the optimizer, nor moved to another thread, since it is assumed to have some form of side effect.

## Performance Considerations

Included are a list of things to be considered when writing Reduct code to maximize performance.

### Lists are Arrays

In Reduct, lists are implemented as flat arrays with the array itself being allocated from an arena with extra tailroom and headroom to either side of the allocated array.

There are several advantages to this system. The first prepend, append or concat to a list is, in the common case, `O(1)` without the need for a copy, since Reduct is strictly functional a list is unlikely to be utilized more than once. This, of course, also applies to operations such as random access, or slicing.

The downside of this system is that operations such as assoc, dissoc, or update will require a copy of the entire list, as such they are `O(n)` operations.

> Previously a "bitmapped vector trie" was used to implement lists in Reduct, which does provide `O(log n)` operations for assoc, dissoc, and update, but it was replaced with the flat array implementation described above as it was decided that assoc, dissoc and update are less common than other operations.

### The Optimizer

The optimizer utilizes an [RVSDG](https://arxiv.org/abs/1912.05036) inspired IR. As such, it can perform a wide variety of optimizations on the IR, including constant folding, dead code elimination and invariant code motion.

As an example of constant folding and algebraic simplification, the code:

```lisp
(def f (lambda (x)
    (merge 
        (("a" 1) ("b" 2))
        (("b" (if {x >= 0} 1 2)))
    )
))
```

Will be simplified to:

```lisp
(def f (lambda (x)
    (("a" 1) ("b" (if {x >= 0} 1 2)))
))
```

The merge, or any association list operation, can be folded away for any association list with constant keys, even if the values are not constant. This also applies to any "get-in" operation.

Combined with the fact that the `import` native is evaluated at compile time (the optimizer can optimize across module boundaries), using modules or libraries can ideally be zero-cost at runtime.

### Automatic Parallelization

There are two forms of parallelization in Reduct. Certain operations, such as `map` or `filter`, are simply implemented to run in parallel when given a large enough list.

For example:

```lisp
(map (range 1000000) (lambda (x) (* x x))) // Will run in parallel.
```

The second form of parallelization is performed by the optimizer when `-O3` is specified. The optimizer will attempt to find independent function calls utilizing the RVSDG IR and emit special `REDUCT_OPCODE_FORK` and `REDUCT_OPCODE_JOIN` opcodes.

For example:

```lisp
(def result1 (my-expensive-func1))
(def result2 (my-expensive-func2))
(def result3 (my-expensive-func3))
(+ result1 result2 result3) /// The optimizer will attempt to execute the three expensive functions in parallel, since they are independent of each other.
```

## Style Guide

There is no strictly enforced style guide, however, here are some recommendations.

### Indentation

Use 4-space indentation.

### Parentheses

If a list spans multiple lines, the closing parentheses should be on its own line, aligned with the opening parentheses. If a list is not spanned across multiple lines, the closing parentheses should be on the same line as the last item.

> The argument for placing parentheses on their own lines, breaking with Lisp tradition, is to reduce the need for plugins or editor features to keep track of parentheses.

For example:

```lisp
(def fib (lambda (n) 
    (if (<= n 1)
        n
        (+ (fib (- n 1)) (fib (- n 2)))
    )
))
```

### Naming

Use `kebab-case` for variable and function names.

```lisp
(def my-variable 10)

(def my-function (lambda (x y)
    (+ x y)
)) 
```

### Parameter alignment

In cases where the same function is called with different arguments depending on some condition, align the arguments to improve readability.

```lisp
(if (is-valid? data)
    (process-data data 100  true  "active")
    (process-data data 0    false "inactive")
)
```

## C Modules

Reduct supports C modules, which are shared libraries or `.c` files that can be loaded at runtime using the `import` native.

To create a C module, define a function named `reduct_module_init` that returns an association list of the module's
exports. It has to be marked with `REDUCT_MODULE_EXPORT`, since symbols are not exported by default on all platforms.

```c
// my_module.c

#include <reduct/reduct.h>

reduct_handle_t my_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    return REDUCT_HANDLE_FROM_NUMBER(52.0);
}

REDUCT_MODULE_EXPORT reduct_handle_t reduct_module_init(reduct_t* reduct)
{
    return REDUCT_HANDLE_CREATE_ALIST(reduct, 1,
        "my-native", REDUCT_HANDLE_CREATE_NATIVE(reduct, my_native)
    );
}
```

To compile the module as a shared library:

```bash
clang -shared -fPIC -I include -o my_module.rdt.so my_module.c
```

Then, in Reduct:

```lisp
(def my-module (import "my_module.rdt.so"))
(my-module.my-native)
```

Alternatively, we could skip compilation and simply load the `.c` file directly:

```lisp
(def my-module (import "my_module.c" "clang" "-I.")) // File first, then the compiler to use, finally any additional compiler flags.
(my-module.my-native)
```

Reduct will automatically compile the `.c` file into a shared library and load it.

The compiled output will be saved as `my_module.rdt.so` and a modification time check will be used to skip recompilation if the source file hasn't changed.

## C API

Included is an example of using Reduct as a library:

```c
// my_file.c
#include <reduct/reduct.h>

#include <stdio.h>
#include <stdlib.h>

char buffer[0x10000];

int main(int argc, char **argv)
{    
    reduct_t* reduct = reduct_new();
    
    reduct_error_t error = REDUCT_ERROR();
    REDUCT_ERROR_TRY(reduct, &error)
    {
        reduct_standard_register(reduct, REDUCT_STANDARD_ALL);

        reduct_handle_t result = reduct_eval_file(reduct, "my_file.rdt", REDUCT_OPTIMIZE_ALL);

        reduct_stringify(reduct, result, buffer, sizeof(buffer));
        printf("%s\n", buffer);
    }

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        fprintf(stderr, "error: %s\n", error.message);
    }

    reduct_free(reduct);
    return 0;
}
```

### C Natives

Reduct allows for the registration of C functions as "natives" that can be called from within Reduct.

To register a native function, use the `reduct_native_register` function:

```c
reduct_handle_t my_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    // ...
    return REDUCT_HANDLE_NONE();
}

// ...

reduct_native_def_t natives[] = {
    {"my-native", my_native},
};
reduct_native_register(reduct, natives, sizeof(natives) / sizeof(reduct_native_def_t));
```

All Reduct standard library functions are available in C, for example, `reduct_is_string()`, `reduct_assoc()`, etc.

### C Schema

A "Schema" system is provided within Reduct to easily allow Association Lists to be parsed into C structures. The reverse is also possible; a C structure can be serialized back into an association list.

For example:

```c
typedef struct {
    char name[32];
    int age;
    double height;
    bool active;
    int category;
    double scores[4];
} person_t;

static const reduct_schema_enum_t categoryEnum[] = {
    {"student", 0},
    {"teacher", 1},
    {"other", 2},
};

static reduct_schema_t personFields[] = {
    REDUCT_SCHEMA_FIELD(person_t, "name", name, STRING),
    REDUCT_SCHEMA_FIELD(person_t, "age", age, INT),
    REDUCT_SCHEMA_FIELD(person_t, "height", height, FLOAT),
    REDUCT_SCHEMA_FIELD(person_t, "active", active, BOOL),
    REDUCT_SCHEMA_FIELD_ENUM(person_t, "category", category, categoryEnum),
    REDUCT_SCHEMA_FIELD_ARRAY(person_t, "scores", scores, FLOAT),
};

reduct_schema_id_t personSchema = REDUCT_SCHEMA_NEW(reduct, personFields);
```

The schema can then be applied to an association list, where each entry is a (key, value) pair:

```lisp
(def person (("name" "Ada") ("age" 36) ("height" 1.7) ("active" true) ("category" "teacher") ("scores" (4.5 3.0 5.0 2.0))))
```

```c
reduct_handle_t personHandle = ...; 

person_t person = {0};
reduct_schema_apply(reduct, personSchema, personHandle, REDUCT_SCHEMA_APPLY_NORMAL, &person);

printf("Name: %s, Age: %d\n", person.name, person.age);
```

Serializing a structure produces the association list it was applied from:

```c
reduct_handle_t personHandle = reduct_schema_serialize(reduct, personSchema, &person);
```

### Documentation

For more information, either consult the doxygen documentation within the headers or the generated documentation found [here](https://kainorberg.github.io/Reduct/html/index.html).

## Benchmarks

The included results were automatically generated using the `run_bench.sh` script, all benchmarks can be found in `bench/`.

All benchmarks were performed on the following system:

- **Timestamp:** `Tue Jun  9 01:52:38 AM CEST 2026`
- **CPU:** `AMD Ryzen 5 3600X 6-Core Processor`
- **OS:** `Fedora Linux 43 (KDE Plasma Desktop Edition)`
- **Kernel:** `7.0.10-100.fc43.x86_64`
- **Reduct:** `Reduct 4.0.2+ef1b2ed`
- **Hyperfine:** `hyperfine 1.20.0`
- **Heaptrack:** `heaptrack 1.5.0`
- **Lua:** `Lua 5.4.8  Copyright (C) 1994-2025 Lua.org, PUC-Rio`
- **LuaJIT:** `LuaJIT 2.1.1767980792 -- Copyright (C) 2005-2026 Mike Pall. https://luajit.org/`
- **Python:** `Python 3.14.4`
- **Janet:** `Janet 1.35.2-meson`

### brainfuck

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 1.7 ± 0.5 | 1.4 | 8.5 | 1.96 ± 0.59 |
| `reduct (-O3)` | 1.7 ± 0.5 | 1.4 | 9.7 | 1.94 ± 0.58 |
| `lua` | 1.2 ± 0.2 | 1.0 | 2.7 | 1.37 ± 0.31 |
| `luajit (jit)` | 1.0 ± 0.2 | 0.9 | 2.6 | 1.20 ± 0.27 |
| `luajit (int)` | 0.9 ± 0.1 | 0.8 | 2.3 | 1.00 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 203.00K |
| `reduct (-O3)` | 203.00K |
| `lua` | 103.77K |
| `luajit (jit)` | 78.38K |
| `luajit (int)` | 78.30K |

---

### fib35

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 433.9 ± 13.2 | 419.3 | 462.6 | 4.10 ± 0.33 |
| `reduct (-O3)` | 105.8 ± 7.8 | 93.3 | 122.8 | 1.00 |
| `lua` | 741.9 ± 25.9 | 713.6 | 778.4 | 7.01 ± 0.57 |
| `luajit (jit)` | 119.3 ± 2.2 | 116.7 | 125.0 | 1.13 ± 0.09 |
| `luajit (int)` | 468.7 ± 29.3 | 439.4 | 502.3 | 4.43 ± 0.43 |
| `python3` | 1048.7 ± 12.3 | 1034.3 | 1077.3 | 9.91 ± 0.74 |
| `janet` | 1502.3 ± 49.2 | 1441.7 | 1558.3 | 14.19 ± 1.15 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 125.25K |
| `reduct (-O3)` | 351.05K |
| `lua` | 102.45K |
| `luajit (jit)` | 78.38K |
| `luajit (int)` | 78.30K |
| `python3` | 1.82M |
| `janet` | 1.07M |

---

### fib65

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 1.1 ± 0.1 | 1.0 | 2.9 | 1.40 ± 0.27 |
| `reduct (-O3)` | 1.1 ± 0.1 | 1.0 | 2.8 | 1.40 ± 0.27 |
| `lua` | 1.0 ± 0.2 | 0.9 | 2.2 | 1.23 ± 0.31 |
| `luajit (jit)` | 0.8 ± 0.1 | 0.7 | 1.8 | 1.00 |
| `luajit (int)` | 0.8 ± 0.1 | 0.7 | 3.0 | 1.00 ± 0.24 |
| `python3` | 12.1 ± 1.3 | 11.3 | 22.5 | 14.71 ± 2.89 |
| `janet` | 3.4 ± 0.5 | 3.1 | 6.5 | 4.19 ± 0.94 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 123.77K |
| `reduct (-O3)` | 123.77K |
| `lua` | 99.38K |
| `luajit (jit)` | 78.30K |
| `luajit (int)` | 78.30K |
| `python3` | 1.82M |
| `janet` | 1.07M |

---

### fizzbuzz

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 4.2 ± 0.2 | 4.0 | 6.2 | 2.87 ± 0.59 |
| `reduct (-O3)` | 4.1 ± 0.1 | 4.0 | 5.2 | 2.85 ± 0.58 |
| `lua` | 6.2 ± 1.1 | 5.7 | 13.5 | 4.27 ± 1.16 |
| `luajit (jit)` | 1.5 ± 0.3 | 1.4 | 3.2 | 1.07 ± 0.28 |
| `luajit (int)` | 1.5 ± 0.3 | 1.3 | 3.1 | 1.00 |
| `janet` | 10.0 ± 1.7 | 9.1 | 20.3 | 6.85 ± 1.83 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 132.85K |
| `reduct (-O3)` | 132.85K |
| `lua` | 105.45K |
| `luajit (jit)` | 78.38K |
| `luajit (int)` | 78.30K |
| `janet` | 1.22M |

---

### mandelbrot_map

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 48.9 ± 2.4 | 46.6 | 62.6 | 1.00 |
| `reduct (-O3)` | 49.2 ± 2.4 | 46.8 | 57.3 | 1.01 ± 0.07 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 768.81K |
| `reduct (-O3)` | 768.81K |

---

### mandelbrot

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 262.2 ± 9.7 | 257.4 | 290.8 | 14.67 ± 1.21 |
| `reduct (-O3)` | 268.2 ± 13.2 | 255.8 | 288.7 | 15.01 ± 1.33 |
| `lua` | 289.5 ± 7.6 | 282.4 | 305.6 | 16.20 ± 1.27 |
| `luajit (jit)` | 17.9 ± 1.3 | 17.5 | 33.8 | 1.00 |
| `luajit (int)` | 124.0 ± 1.0 | 123.2 | 128.1 | 6.94 ± 0.51 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 173.48K |
| `reduct (-O3)` | 173.48K |
| `lua` | 112.02K |
| `luajit (jit)` | 78.38K |
| `luajit (int)` | 78.30K |

---

## Testing

Testing is done via the `tests/run_tests.sh` script, which is ran via [github actions](https://github.com/KaiNorberg/Reduct/blob/main/.github/workflows/test.yml) on Ubuntu, Windows and macOS.

The script will compile the CLI tool with clang `-fsanitize=address,undefined`, run a set of test scripts found in `tests/` and then use libfuzzer to fuzz the parser, compiler and optimizer.

In addition to the test script, the code base heavily uses assertions to, hopefully, catch any potential bugs or regressions.

## Grammar

The grammar of Reduct is designed to be as straight forward as possible, the full grammar using [EBNF](https://en.wikipedia.org/wiki/Extended_Backus%E2%80%93Naur_form) can be found below.

```ebnf
file = [ shebang ], { expression | white_space | comment } ;
expression = item | infix ;
handle = item | number ;
item = list | string ;

infix =  "{", { expression | white_space | comment }, "}" ;

shebang = "#!", { character | " " | "\t" }, [ "\n" | "\r" ] ;

list = "(", { expression | white_space | comment }, ")" ;

callable = symbol | lambda ;
lambda = "(", "lambda", "(", { symbol }, ")", { expression }, ")" ;

string = quoted_string | symbol ;
quoted_string = '"', { character | white_space | escape_sequence }, '"' ;
symbol = character, { character } ;

number = decimal_integer | hex_integer | octal_integer | binary_integer | float ;

truthy = expression - { false | none } ;
falsy  = false | none ;

true = "true" ;
false = "false" ;
none = "none" ;

zero = decimal_zero | hex_zero | octal_zero | binary_zero ;
decimal_zero = [ sign ], "0", { [ "_" ], "0" }, [ ".", { [ "_" ], "0" } ], [ ( "e" | "E" ), [ sign ], digit, { [ "_" ], digit } ] ;
hex_zero     = [ sign ], "0", ( "x" | "X" ), "0", { [ "_" ], "0" } ;
octal_zero   = [ sign ], "0", ( "o" | "O" ), "0", { [ "_" ], "0" } ;
binary_zero  = [ sign ], "0", ( "b" | "B" ), "0", { [ "_" ], "0" } ;

decimal_integer = [ sign ], digit, { [ "_" ], digit } ;
hex_integer = [ sign ], "0", ( "x" | "X" ), hex, { [ "_" ], hex } ;
octal_integer = [ sign ], "0", ( "o" | "O" ), octal, { [ "_" ], octal } ;
binary_integer = [ sign ], "0", ( "b" | "B" ), binary, { [ "_" ], binary } ;

float = float_number | float_naked_decimal | float_trailing_decimal | scientific_number | special_float ;

float_number = [ sign ], digit, { [ "_" ], digit }, ".", digit, { [ "_" ], digit }, [ ( "e" | "E" ), [ sign ], digit, { [ "_" ], digit } ] ;
float_naked_decimal = [ sign ], ".", digit, { [ "_" ], digit }, [ ( "e" | "E" ), [ sign ], digit, { [ "_" ], digit } ] ;
float_trailing_decimal = [ sign ], digit, { [ "_" ], digit }, ".", [ ( "e" | "E" ), [ sign ], digit, { [ "_" ], digit } ] ;
scientific_number = [ sign ], digit, { [ "_" ], digit }, ( "e" | "E" ), [ sign ], digit, { [ "_" ], digit } ;
special_float = ( [ sign ], ( "i" | "I" ), ( "n" | "N" ), ( "f" | "F" ) ) | ( ( "n" | "N" ), ( "a" | "A" ), ( "n" | "N" ) ) ;

comment = line_comment | block_comment ;
line_comment = "//", { character | " " | "\t" }, [ "\n" | "\r" ] ;
block_comment = "/*", { character | white_space }, "*/" ;

white_space = " " | "\t" | "\n" | "\r" ;
escape_sequence = "\\", ( "a" | "b" | "e" | "f" | "n" | "r" | "t" | "v" | "\\" | "'" | '"' | "?" | ( "x", hex, hex ) ) ;

character = letter | digit | punctuation ;

punctuation = sign | "!" | "$" | "%" | "&" | "*" | "." | "/" | ":" | "<" | "=" | ">" | "?" | "@" | "^" | "_" | "|" | "~" | "{" | "}" | "[" | "]" | "#" | "," | ";" | "`" ;
sign = "+" | "-" ;

hex = digit | "A" | "B" | "C" | "D" | "E" | "F" | "a" | "b" | "c" | "d" | "e" | "f" ;
digit = octal | "8" | "9" ;
octal = binary | "2" | "3" | "4" | "5" | "6" | "7" ;
binary = "0" | "1" ;

letter = upper_case | lower_case ;
upper_case = "A" | "B" | "C" | "D" | "E" | "F" | "G" | "H" | "I" | "J" | "K" | "L" | "M" | "N"| "O" | "P" | "Q" | "R" | "S" | "T" | "U"| "V" | "W" | "X" | "Y" | "Z" ;
lower_case = "a" | "b" | "c" | "d" | "e" | "f" | "g" | "h" | "i" | "j" | "k" | "l" | "m" | "n"| "o" | "p" | "q" | "r" | "s" | "t" | "u"| "v" | "w" | "x" | "y" | "z" ;
```

> Note the difference between the terms "item" and "expression", the term "item" will be used to refer to the in memory structure while a "expression" refers to the textual representation of an item. Meaning that an expression evaluates to an item.
>
> An unquoted symbol whose text reads as a number is that number, so `1.5` and `4` are numbers while `4atom` is a string, and
> quoting decides the rest: `"1.5"` is always a string. A symbol containing dots is dot access, so `1.5.5` reads as
> `(get-in 1 ("5" "5"))`.

Included is a list of the final value for each escape sequence:

| Escape Sequence | Description | Final Value |
|-----------------|-------------|-------------|
| `\a` | Alert (bell) | `0x07` |
| `\b` | Backspace | `0x08` |
| `\e` | Escape | `0x1B` |
| `\f` | Formfeed | `0x0C` |
| `\n` | Newline | `0x0A` |
| `\r` | Carriage Return | `0x0D` |
| `\t` | Horizontal Tab | `0x09` |
| `\v` | Vertical Tab | `0x0B` |
| `\\` | Backslash | `\` |
| `\'` | Single Quote | `'` |
| `\"` | Double Quote | `"` |
| `\?` | Question Mark | `?` |
| `\xHH` | Hexadecimal value | `0xHH` |

### Default Constants

The following constants are defined by default in the Reduct environment:

| Constant | Value |
|----------|-------|
| `true`   | `true` |
| `false`  | `false` |
| `none`   | `none` |
| `pi`     | `3.14159265358979323846` |
| `e`      | `2.7182818284590452354` |

### Intrinsics

#### Core & Evaluation

**`(quote <expression>) -> <expression>`**

Returns the provided expression without evaluating it.

**`(recur {expression}) -> <item>`**

Calls the currently executing lambda with the provided arguments.

**`(list {expression} ) -> <list>`**

Returns a new list containing the results of evaluating each expression.

**`(do <expression> {expression}) -> <item>`**

Evaluates each expression in sequence and returns the result of the last one.

**`(lambda ( {arg: symbol} [*rest: symbol] ) <expression> {expression} ) -> <lambda>`**

Returns a user-defined anonymous function. When called, the body expressions are evaluated in sequence, and the result of the last expression is returned.

If a rest parameter (prefixed with `*`) is provided, all remaining arguments are bundled into a list with the specified name.

For example:

```lisp
(def sum (lambda (*numbers)
    (reduce numbers 0 +)
))

(sum 1 2 3) // Evaluates to 6
```

**`(-> <initial: expression> {step: expression}) -> <item>`**

Returns the result of a series of threaded expressions, where the result of each expression is passed as the first argument to the next.

**`(def <name: string> <value: item>) -> <value: item>`**
  
Defines a variable with the given name and value within the current scope.

Note that there is no `let` intrinsic in Reduct, this is because using `def` within a `do` block accomplishes the same result as a `let` expression in other Lisps:

For example:

```lisp
(do
    (def x 10)
    (def y 20)
    (+ x y)
) // Evaluates to 30

(let ((x 10) (y 20))
    (+ x y)
) // Would evaluate to 30
```

**`(import <path: string> [compiler: string] [compiler-args: string]) -> <item>`**

Offers three modes, depending on the file extension:

1. **`.so` / `.dll` / `.dylib`**: Loads a pre-compiled shared library as a C module.
2. **`.c`**: Compiles the C file into a shared library using the specified compiler and flags, then loads it.
3. **`.rdt` / other**: Parses and evaluates the file at the provided path, returning the result.

Primarily intended to be used for importing libraries or modules, where libraries return a association list.

For example:

```lisp
// math.rdt
(def add (lambda (a b) (+ a b)))
(def sub (lambda (a b) (- a b)))

(list
    ("add" add)
    ("sub" sub)
)

// my_file.rdt
(def math (import "math.rdt"))

((get-in math "add") 1 2) // Returns 3
(math.add 1 2) // Returns 3
```

---

#### Control Flow & Logic

**`(if <cond: item> <then: item> [else: item]) -> <item>`**

Evaluates `<then>` if `<cond>` is truthy, otherwise evaluates `<else>` if provided, otherwise returns `none`.

**`(cond ( <cond: item> <val: item> ) { ( <cond: item> <val: item> ) }) -> <item>`**

Evaluates each condition in order, returning the value associated with the first truthy condition, or `none` if no condition is truthy.

**`(match <target: item> ( <val: item> <res: item> ) { ( <val: item> <res: item> ) }  <default: item>) -> <item>`**

Evaluates the target, then compares it against each case value. Returns the result of the first matching case.

**`(and <item> {item}) -> <item>`**

Evaluates arguments left-to-right, returning the last truthy value, or the first falsy value if any are falsy. Will stop evaluating arguments as soon as one is falsy. With no arguments it returns `true`.

**`(or <item> {item}) -> <item>`**

Evaluates arguments left-to-right, returning the first truthy value, or the last falsy value if all are falsy. Will stop evaluating arguments as soon as one is truthy. With no arguments it returns `false`.

**`(not <item>) -> <true|false>`**

Returns `true` if the argument is falsy, otherwise `false`.

---

#### Binary Operators

**`(+ <number> {number}) -> <number>`**

Returns the sum of all arguments. If only one argument is provided, returns its self.

**`(- <number> {number}) -> <number>`**

Returns the result of subtracting the sum of all arguments from the first argument. If only one argument is provided, returns its negation.

**`(* <number> {number}) -> <number>`**

Returns the product of all arguments. If only one argument is provided, returns its self.

**`(/ <number> {number}) -> <number>`**

Returns the result of dividing the first argument by the subsequent arguments. If only one argument is provided, returns its reciprocal.

If a division by zero occurs, the evaluation fails.

**`(% <number> <number>) -> <number>`**

Returns the remainder of dividing the first argument by the second (modulo).

If a division by zero occurs, the evaluation fails.

**`(++ <number>) -> <number>`**

Returns the argument incremented by one.

**`(-- <number>) -> <number>`**

Returns the argument decremented by one.

**`(& <integer> <integer> {integer}) -> <integer>`**

Returns the bitwise AND of all arguments.

**`(| <integer> <integer> {integer}) -> <integer>`**

Returns the bitwise OR of all arguments.

**`(^ <integer> <integer> {integer}) -> <integer>`**

Returns the bitwise XOR of all arguments.

**`(~ <integer>) -> <integer>`**

Returns the bitwise NOT of the argument.

**`(<< <val: integer> <shift: integer>) -> <integer>`**

Returns the value bitwise shifted left.

**`(>> <val: integer> <shift: integer>) -> <integer>`**

Returns the value bitwise shifted right.

---

#### Comparison

**`(== <item> <item> {item}) -> <true|false>`**

Returns `true` if all arguments are equal, comparing numbers numerically and other items by the same rules that order them, otherwise `false`.

Will stop evaluating arguments as soon as one is not equal.

**`(!= <item> <item> {item}) -> <true|false>`**

Returns `true` if any arguments are not equal, otherwise `false`.

Will stop evaluating arguments as soon as any pair of arguments are not equal.

**`(< <item> <item> {item}) -> <true|false>`**

Returns `true` if each argument is less than the next, otherwise `false`.

Will stop evaluating arguments as soon as one is not less than the next.

**`(<= <item> <item> {item}) -> <true|false>`**

Returns `true` if each argument is less than or equal to the next, otherwise `false`.

Will stop evaluating arguments as soon as one is not less than or equal to the next.

**`(> <item> <item> {item}) -> <true|false>`**

Returns `true` if each argument is greater than the next, otherwise `false`.

Will stop evaluating arguments as soon as one is not greater than the next.

**`(>= <item> <item> {item}) -> <true|false>`**

Returns `true` if each argument is greater than or equal to the next, otherwise `false`.

Will stop evaluating arguments as soon as one is not greater than or equal to the next.

---

### Standard Library

#### State Management

**`(world!) -> <list>`**

Returns an empty list representing the "world state". Intended to be utilized for state threading. 

#### Error Handling

**`(assert! <state: item> <cond: item> <msg: item>) -> <cond: item>`**

Evaluates `<cond>`. If it is falsy, the evaluation fails and throws an error with `<msg>` as the message. Will return the provided state as the first argument for easy threading.

**`(throw! <msg: string>)`**

Throws an error with the given string being the error message.

**`(try <callable> <catch: lambda>) -> <item>`**

Calls the provided callable. If an error occurs during evaluation, the `<catch>` lambda is executed with the error message as its argument. Otherwise, returns the result of the callable.

---

#### Higher-Order Functions

**`(map <list> <callable>) -> <list>`**

Returns a new list by applying `<callable>` to each item in `<list>`. The `<callable>` must accept a single argument.

**`(filter <list> <callable>) -> <list>`**

Returns a new list containing only items from `<list>` for which `<callable>` returns a truthy value. The `<callable>` must accept a single argument.

**`(reduce <list> [initial: item] <callable>) -> <item>`**

Reduces `<list>` to a single value. The `<callable>` must accept two arguments: the `accumulator` (which starts as `[initial]` or the first item of `<list>` in which case the first item is skipped) and the current `item`, and it should return the new accumulator value.

**`(apply <list> <callable>) -> <item>`**

Calls the callable with the items within the list as its arguments.

**`(any? <list> [callable]) -> <item>`**

Returns the first item in the list that satisfies the provided `callable` (or is truthy if no callable is provided), or `none` if no item does. The result is the item itself, so it can be used directly as a condition and passed to `or` to supply a default.

**`(all? <list> [callable]) -> <true|false>`**

Returns `true` if all items in the list satisfy the provided `callable` (or are truthy if no callable is provided), otherwise `false`.

**`(sort <list> [callable]) -> <list>`**

Returns a new list containing the sorted items of the list. The sort is guaranteed to be stable.

If a `callable` is provided, it should accept two arguments and return a truthy value if the first argument should appear before the second.

If no `callable` is specified, then items are sorted in ascending order.

**`(find <list> <callable>) -> <item>`**

Returns the first item in the list for which the `<callable>` returns a truthy value. If no such item is found, returns `none`.

---

#### Sequences (Lists & Strings)

Lists and strings are limited to 4294967295 items or characters, an operation that would produce a longer sequence throws an error.

**`(len <item>) -> <number>`**

Returns the total number of items in the list and the number of characters in the string.

**`(nth <item> <n: number> [default: item]) -> <item>`**

Returns the n-th item of a list or the n-th character of a string as a new string. A negative index counts from the end of the sequence, so `-1` is the final item and `-2` the one before it.

If the index is out of bounds, returns `[default]` or `none`. An index that is still negative after counting from the end is out of bounds, so `(nth (list 1 2 3) -5)` returns `none` rather than an error.

**`(range [start: number] <end: number> [step: number]) -> <list>`**

Returns a new list containing a sequence of numbers from `<start>` up to (but not including) `<end>`, incremented by `<step>`. If `<step>` is not provided, it defaults to `1`.

**`(repeat <item> <n: number>) -> <list>`**

Returns a new list containing the original item repeated `<n>` times.

**`(concat {item}) -> <item>`**

Returns a new string or list by concatenating all items. If any of the items is a list, the result will be a list, otherwise it will be a string.

When the result is a list, each list argument contributes all of its items and any other argument contributes a single item, so `(concat (list 1 2) "x")` returns `(1 2 "x")`.

**`(append <list> {item}) -> <item>`**

Returns a new list by appending all items to the end of the first argument.

**`(prepend <list> {item}) -> <item>`**

Returns a new list by prepending all items to the beginning of the first argument.

**`(first <item>) -> <item>`**

Returns the first item of a list or the first character of a string as a new string.

**`(last <item>) -> <item>`**

Returns the last item of a list or the last character of a string as a new string.

**`(rest <item>) -> <item>`**

Returns a new list containing all except the first item of a list or a string containing all except the first character of a string.

**`(init <item>) -> <item>`**

Returns a new list containing all but the last item of a list or a string containing all but the last character of a string.

**`(slice <item> <start: number> [end: number]) -> <item>`**

Returns a sub-list or sub-string of `<item>` starting from the `<start>` index to the `<end>` index. If `<end>` is not provided, it slices to the end of the item. Negative indices can be used to count from the end.

**`(assoc <item> <n: number> <value: item> [fill: item]) -> <item>`**

Returns a new list or string with the n-th element replaced by `<value>`. If n is negative, it replaces the n-th item or character from the end.

If the index is out of bounds and a `fill` value is provided, the list or string will be extended to accommodate the new value using `fill` as padding. If no `fill` value is provided, an out of bounds access will throw an error.

**`(dissoc <item> <n: number>) -> <item>`**

Returns a new list or string with the n-th element removed. If n is negative, it removes the n-th item or character from the end.

**`(update <item> <n: number> <callable> [fill: item]) -> <item>`**

Returns a new list or string with the n-th element updated by applying `<callable>` to it. The `<callable>` must accept a single argument. If n is negative, it updates the n-th item or character from the end.

If the index is out of bounds and a `fill` value is provided, the list or string will be extended to accommodate the new value using `fill` as padding, and the `callable` will be applied to the `fill` value to produce the new element. If no `fill` value is provided, an out of bounds access will throw an error.

**`(index-of <item> <subitem: item>) -> <number>`**

Returns the index of the first occurrence of the subitem in the item.

If the subitem is not found, returns `none`.

**`(reverse <item>) -> <item>`**

Returns a new list containing the items of `<item>` in reverse order or a string containing the characters of `<item>` in reverse order.

**`(flatten <list> [depth: number]) -> <list>`**

Returns a new list with all sub-lists flattened into a single list. If a `depth` is provided, it specifies how many levels of nesting should be flattened.

**`(contains? <item> <subitem: item>) -> <true|false>`**

Returns `true` if the provided item is a string that contains the subitem as a substring or a list that contains an item equal to the subitem, otherwise `false`.

**`(replace <item> <old: item> <new: item>) -> <item>`**

Returns a new string or list with all occurrences of `<old>` replaced by `<new>`.

**`(unique <list>) -> <list>`**

Returns a new list containing only the unique items from the provided list, preserving their original order.

**`(chunk <list> <n: number>) -> <list>`**

Returns a new list of sub-lists, where each sub-list contains <n> items from the original list. The final sub-list may be shorter. A chunk size that is larger than the list produces a single sub-list, and `<n>` must be positive.

**`(get-in <list> <path: list|string> [default: item]) -> <item>`**

Returns the second item of the sub-list at the specified path within a nested association list. The path can be a string for a single level or a list for nested access. If the path is not found, returns `[default]` or `none`.

Every key in the path must be a string, keys are compared by identity.

```lisp
(def data (("a" 1) ("b" 2) ("c" (("d" 3)))))
(get-in data ("c" "d")) // Returns 3
```

**`(assoc-in <list> <path: list|string> <value: item>) -> <list>`**

Returns a new list with the value at the specified path replaced by `<value>`. If the path does not exist, it will be created.

Every key in the path must be a string.

**`(dissoc-in <list> <path: list|string>) -> <list>`**

Returns a new list with the item at the specified path removed.

Every key in the path must be a string.

**`(update-in <list> <path: list|string> <callable>) -> <list>`**

Returns a new list with the value at the specified path updated by applying `<callable>` to it.

**`(keys <list>) -> <list>`**

Returns a new list containing the first item of every sub-list.

**`(values <list>) -> <list>`**

Returns a new list containing the second item of every sub-list.

**`(merge <list> {list}) -> <list>`**

Returns a new list containing all unique keys from all provided association lists, with values from later lists overwriting those from earlier ones.

**`(explode <string> {string}) -> <list>`**

Returns the provided strings as a list of the integer values for each character.

**`(implode <list> {list}) -> <string>`**

Returns a new string created by converting the provided lists of integer values back into their corresponding ASCII characters.

---

#### String Manipulation

**`(starts-with? <item> <prefix: item>) -> <true|false>`**

Returns `true` if the provided item is a string that starts with the prefix or a list whose first item is the prefix, otherwise `false`.

**`(ends-with? <item> <suffix: item>) -> <true|false>`**

Returns `true` if the provided item is a string that ends with the suffix or a list whose last item is the suffix, otherwise `false`.

**`(join <list> <separator: string>) -> <string>`**

Returns a new string created by joining all items in `<list>` with `<separator>`. Every item must be a string.

**`(split <string: string> <separator: string>) -> <list>`**

Returns a new list by splitting `<string>` into sub-strings at each occurrence of `<separator>`. An empty separator splits the string into its individual characters. A separator that is longer than the string can never match, so the whole string is returned as the only part.

**`(upper <string: string>) -> <string>`**

Returns a new string with all characters converted to uppercase.

**`(lower <string: string>) -> <string>`**

Returns a new string with all characters converted to lowercase.

**`(trim <string: string>) -> <string>`**

Returns a new string with leading and trailing whitespace removed.

---

#### Introspection

**`(string? <item> {item}) -> <true|false>`**

Returns `true` if all items are strings, otherwise `false`. Numbers are not strings.

**`(number? <item> {item}) -> <true|false>`**

Returns `true` if all items are numbers, otherwise `false`.

**`(lambda? <item> {item}) -> <true|false>`**

Returns `true` if all items are lambdas, otherwise `false`.

**`(native? <item> {item}) -> <true|false>`**

Returns `true` if all items are natives, otherwise `false`.

**`(callable? <item> {item}) -> <true|false>`**

Returns `true` if all items are lambdas or natives, otherwise `false`.

**`(list? <item> {item}) -> <true|false>`**

Returns `true` if all items are lists, otherwise `false`.

**`(empty? <item> {item}) -> <true|false>`**

Returns `true` if all items are empty lists `()` or empty strings `""`, otherwise `false`. Only lists and strings can be tested, any other type is an error.

**`(true? <item> {item}) -> <true|false>`**

Returns `true` if all items are `true`, otherwise `false`.

**`(false? <item> {item}) -> <true|false>`**

Returns `true` if all items are `false`, otherwise `false`.

**`(none? <item> {item}) -> <true|false>`**

Returns `true` if all items are `none`, otherwise `false`.

**`(exact== <item> <item> {item}) -> <true|false>`**

Returns `true` if all arguments are exactly equal using string comparison, otherwise `false`.

Will stop evaluating arguments as soon as one is not equal.

**`(exact!= <item> <item> {item}) -> <true|false>`**

Returns `true` if any arguments are not exactly equal using string comparison, otherwise `false`.

Will stop evaluating arguments as soon as any pair of arguments are not equal.

---

#### Type Casting

**`(number <string>) -> <number>`**

Reads the string as a number, returning a number argument unchanged. Raises an error if the text does not spell a number.

---

**`(string <number>) -> <string>`**

Writes a number as text, returning a string argument unchanged.

---

#### System & Environment

**`(eval <item>) -> <item>`**

Evaluates the provided item and returns the result.

**`(parse <string>) -> <expression>`**

Parses the provided string into a Reduct expression without evaluating it.

**`(run <string>) -> <item>`**

Parses and evaluates the provided string.

#### IO

An IO descriptor is an opaque number that names an open stream. The three standard streams are always open, and every
other descriptor is created by `open!` and released by `close!`.

Like every other effect, each function here takes the world value as its first argument and returns the next one, so the
order the effects happen in is the order the state is threaded in. A function that reads returns what it read, and that
is what the next step is given.

For example:

```lisp
(-> (world!)
    (read-file! "input.txt")
    (upper)
    (to-file! "output.txt"))
```

**`(stdin) -> <descriptor>`**, **`(stdout) -> <descriptor>`**, **`(stderr) -> <descriptor>`**

Returns the descriptor of a standard stream.

**`(open! <world: item> <path: string> <mode: string>) -> <descriptor>`**

Opens the file at the given path and returns a descriptor for it. The mode is one of `"r"`, `"w"`, `"a"`, `"r+"`, `"w+"` or
`"a+"`, with the meaning it has in C.

**`(close! <world: item> <descriptor>) -> <item>`**

Closes a stream and releases its descriptor.

**`(read! <world: item> <descriptor> <count: number>) -> <string> | <none>`**

Reads at most `<count>` bytes from a stream and returns them as a string, or `none` at the end of the stream. 

**`(read-line! <world: item> <descriptor>) -> <string> | <none>`**

Reads one line from a stream without its line ending, or returns `none` at the end of the stream.

**`(read-lines! <world: item> <descriptor>) -> <list>`**

Reads every line left in a stream.

**`(read-all! <world: item> <descriptor>) -> <string>`**

Reads a stream to its end.

**`(write! <world: item> <descriptor> <content: string>) -> <item>`**

Writes the string to a stream and returns the provided state.

**`(write-line! <world: item> <descriptor> <content: string>) -> <item>`**

Writes the string and a newline to a stream and returns the provided state.

**`(flush! <world: item> <descriptor>) -> <item>`**

Flushes the buffered output of a stream.

**`(seek! <world: item> <descriptor> <offset: number>) -> <number>`**

Moves a stream to an absolute offset and returns the new position.

**`(tell! <world: item> <descriptor>) -> <number>`**

Returns the offset of the next byte to read or write from a stream.

**`(read-file! <world: item> <path: string>) -> <string>`**

Reads the file at the given path and returns its contents.

**`(write-file! <world: item> <path: string> <content: string>) -> <item>`**

Writes the string to the file at the given path, creating or truncating it, and returns the provided state.

**`(append-file! <world: item> <path: string> <content: string>) -> <item>`**

Appends the string to the file at the given path, creating it if it is missing, and returns the provided state.

**`(to-file! <content: string> <path: string>) -> <string>`**

Writes the string to the file at the given path and returns it unchanged, so that a chain can write what it has just
produced.

**`(stat! <world: item> <path: string>) -> <list> | <none>`**

Returns an association list describing the path, with the keys `"type"`, one of `"file"`, `"directory"` or `"other"`,
`"size"` and `"modified"`, or `none` if the path does not exist.

**`(read-dir! <world: item> <path: string>) -> <list> | <none>`**

Returns the names of the entries of a directory, sorted and without the current and parent directories. An existing
directory with no entries gives the empty list `()`, while a directory that does not exist gives `none`.

**`(remove! <world: item> <path: string>) -> <item>`**

Removes a file or an empty directory.

**`(rename! <world: item> <from: string> <to: string>) -> <item>`**

Moves or renames a file or a directory.

**`(mkdir! <world: item> <path: string>) -> <item>`**

Creates a directory, whose parent must exist.

**`(cwd! <world: item>) -> <string>`**

Returns the working directory of the process, which is what relative paths are resolved against.

**`(chdir! <world: item> <path: string>) -> <item>`**

Changes the working directory of the process.

**`(print! <state: item> {item}) -> <state: item>`**

Prints the string representation of the arguments to the standard output. Returns the provided state.

**`(println! <state: item> {item}) -> <state: item>`**

Prints the string representation of the arguments to the standard output, followed by a newline. Returns the provided
state.

**`(echo! <state: item> {item}) -> <state: item>`**

Prints the string representation of every argument, the provided state included, followed by a newline, and returns the
state.

**`(ord <string: string>) -> <number>`**

Converts an ascii character to its integer value.

**`(chr <number>) -> <string>`**

Converts an integer value to its ascii character.

**`(format <format: string> {item}) -> <string>`**

Returns a formatted string using python-like formatting, where `{}` is used as a placeholder for the provided arguments.
Positional arguments can be used to specify the index of the argument to be used, for example `{0}`.

```lisp
(format "Hello, {}!" "World") // Returns "Hello, World!"
(format "{1} {0}" "World" "Hello") // Returns "Hello World"
```

**`(now!) -> <number>`**

Returns the current time in seconds since the Unix epoch.

**`(uptime!) -> <number>`**

Returns the current time in milliseconds since program start.

**`(env!) -> <list>`**

Returns all environment variables as association sub-lists.

**`(args!) -> <list>`**

Returns the arguments that the program was given, as a list of strings, which is everything after the input or `()` if
there was nothing.

---

#### Math & Trigonometry

**`(min <val: number> {number}) -> <number>`**

Returns the smallest of all arguments.

**`(max <val: number> {number}) -> <number>`**

Returns the largest of all arguments.

**`(clamp <val: number> <min: number> <max: number>) -> <number>`**

Restricts a value to be between the given minimum and maximum.

**`(abs <val: number>) -> <number>`**

Returns the absolute value of the argument.

**`(floor <val: number>) -> <number>`**

Returns the largest integer less than or equal to the argument.

**`(ceil <val: number>) -> <number>`**

Returns the smallest integer greater than or equal to the argument.

**`(round <val: number>) -> <number>`**

Returns the argument rounded to the nearest integer.

**`(pow <base: number> <exp: number>) -> <number>`**

Returns the base raised to the power of the exponent.

**`(exp <val: number>) -> <number>`**

Returns the exponential of the argument.

**`(log <val: number> [base: number]) -> <number>`**

Returns the natural logarithm of the argument, or the specified logarithm of the argument.

**`(sqrt <val: number>) -> <number>`**

Returns the square root of the argument.

**`(sin <val: number>) -> <number>`**

Returns the sine of the argument.

**`(cos <val: number>) -> <number>`**

Returns the cosine of the argument.

**`(tan <val: number>) -> <number>`**

Returns the tangent of the argument.

**`(asin <val: number>) -> <number>`**

Returns the arcsine of the argument.

**`(acos <val: number>) -> <number>`**

Returns the arccosine of the argument.

**`(atan <val: number>) -> <number>`**

Returns the arctangent of the argument.

**`(atan2 <y: number> <x: number>) -> <number>`**

Returns the arctangent of the quotient of its arguments.

**`(sinh <val: number>) -> <number>`**

Returns the hyperbolic sine of the argument.

**`(cosh <val: number>) -> <number>`**

Returns the hyperbolic cosine of the argument.

**`(tanh <val: number>) -> <number>`**

Returns the hyperbolic tangent of the argument.

**`(asinh <val: number>) -> <number>`**

Returns the inverse hyperbolic sine of the argument.

**`(acosh <val: number>) -> <number>`**

Returns the inverse hyperbolic cosine of the argument.

**`(atanh <val: number>) -> <number>`**

Returns the inverse hyperbolic tangent of the argument.

**`(rand! <min: number> <max: number>) -> <number>`**

Returns a random number between the given range.

**`(seed! <val: number>) -> <none>`**

Seeds the random number generator.
