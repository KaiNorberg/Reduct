#define REDUCT_INLINE
#include "reduct_version.h"
#include <reduct/reduct.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

typedef enum
{
    REDUCT_CLI_SOURCE_NONE,
    REDUCT_CLI_SOURCE_FILE,
    REDUCT_CLI_SOURCE_EXPRESSION,
    REDUCT_CLI_SOURCE_STDIN,
} reduct_cli_source_t;

typedef struct
{
    reduct_cli_source_t source;
    const char* path;
    const char* expression;
    const char** includePaths;
    size_t includePathCount;
    const char* irOutputPath;
    int argumentStart;
    reduct_optimize_flags_t optimizeFlags;
    bool parseOnly;
    bool disassemble;
    bool silent;
    bool time;
    bool help;
    bool version;
} reduct_cli_options_t;

static void reduct_cli_print_usage(FILE* file, const char* program)
{
    fprintf(file, "Reduct %s\n", REDUCT_FULL_VERSION_STRING);
    fprintf(file, "\nUsage:\n");
    fprintf(file, "  %s [options] <file> [arguments]\n", program);
    fprintf(file, "  %s [options] -e <expression> [arguments]\n", program);
    fprintf(file, "  %s [options] - [arguments]\n", program);
    fprintf(file, "\nOptions:\n");
    fprintf(file, "  -e <expression>    Evaluate an expression instead of a file\n");
    fprintf(file, "  -p, --parse-only   Print the parsed program without evaluating it\n");
    fprintf(file, "  -d, --disassemble  Print the compiled bytecode instead of the value\n");
    fprintf(file, "      --ir <file>    Write the optimized IR graph to <file> as Graphviz\n");
    fprintf(file, "  -O<level>          Set the optimization level, 0 to 3 (default 3)\n");
    fprintf(file, "  -I <path>          Add a directory to the module search path\n");
    fprintf(file, "  -s, --silent       Do not print the evaluated value\n");
    fprintf(file, "  -t, --time         Report the wall clock time spent in each stage\n");
    fprintf(file, "  -h, --help         Print this help text and exit\n");
    fprintf(file, "  -v, --version      Print version information and exit\n");
    fprintf(file, "\nEnvironment:\n");
    fprintf(file, "  REDUCT_PATH        Module search directories, separated by ':' or ';'\n");
    fprintf(file,
        "\nEverything after the input belongs to the program and is available as (args!). Options come before it.\n");
}

static void reduct_cli_report_timings(double parse, double compile, double evaluate)
{
    fprintf(stderr, "reduct: parse %.2fms", parse * 1000.0);
    if (compile >= 0.0)
    {
        fprintf(stderr, ", compile %.2fms", compile * 1000.0);
    }
    if (evaluate >= 0.0)
    {
        fprintf(stderr, ", eval %.2fms", evaluate * 1000.0);
    }
    fputc('\n', stderr);
}

static const char* reduct_cli_take_value(int argc, char** argv, int* index, const char* name)
{
    if (*index + 1 >= argc)
    {
        fprintf(stderr, "error: %s requires an argument\n", name);
        return NULL;
    }

    return argv[++(*index)];
}

static void reduct_cli_set_input(reduct_cli_options_t* options, const char* argument)
{
    if (strcmp(argument, "-") == 0)
    {
        options->source = REDUCT_CLI_SOURCE_STDIN;
        return;
    }

    options->source = REDUCT_CLI_SOURCE_FILE;
    options->path = argument;
}

static bool reduct_cli_parse_optimization(const char* level, reduct_optimize_flags_t* flags)
{
    if (*level == '\0' || strcmp(level, "3") == 0)
    {
        *flags = REDUCT_OPTIMIZE_O3;
        return true;
    }

    if (strcmp(level, "0") == 0)
    {
        *flags = REDUCT_OPTIMIZE_NONE;
        return true;
    }

    if (strcmp(level, "1") == 0)
    {
        *flags = REDUCT_OPTIMIZE_O1;
        return true;
    }

    if (strcmp(level, "2") == 0)
    {
        *flags = REDUCT_OPTIMIZE_O2;
        return true;
    }

    return false;
}

static bool reduct_cli_parse_options(int argc, char** argv, reduct_cli_options_t* options)
{
    options->argumentStart = argc;

    for (int index = 1; index < argc; ++index)
    {
        const char* argument = argv[index];

        if (argument[0] != '-' || strcmp(argument, "-") == 0)
        {
            reduct_cli_set_input(options, argument);
            options->argumentStart = index + 1;
            return true;
        }

        if (strcmp(argument, "-h") == 0 || strcmp(argument, "--help") == 0)
        {
            options->help = true;
        }
        else if (strcmp(argument, "-v") == 0 || strcmp(argument, "--version") == 0)
        {
            options->version = true;
        }
        else if (strcmp(argument, "-s") == 0 || strcmp(argument, "--silent") == 0)
        {
            options->silent = true;
        }
        else if (strcmp(argument, "-p") == 0 || strcmp(argument, "--parse-only") == 0)
        {
            options->parseOnly = true;
        }
        else if (strcmp(argument, "-d") == 0 || strcmp(argument, "--disassemble") == 0)
        {
            options->disassemble = true;
        }
        else if (strcmp(argument, "-t") == 0 || strcmp(argument, "--time") == 0)
        {
            options->time = true;
        }
        else if (strcmp(argument, "-e") == 0)
        {
            const char* value = reduct_cli_take_value(argc, argv, &index, "-e");
            if (value == NULL)
            {
                return false;
            }

            options->source = REDUCT_CLI_SOURCE_EXPRESSION;
            options->expression = value;
            options->argumentStart = index + 1;
            return true;
        }
        else if (strcmp(argument, "-I") == 0)
        {
            const char* value = reduct_cli_take_value(argc, argv, &index, "-I");
            if (value == NULL)
            {
                return false;
            }

            options->includePaths[options->includePathCount++] = value;
        }
        else if (strcmp(argument, "--ir") == 0)
        {
            const char* value = reduct_cli_take_value(argc, argv, &index, "--ir");
            if (value == NULL)
            {
                return false;
            }

            if (options->irOutputPath != NULL)
            {
                fprintf(stderr, "error: --ir was given more than once\n");
                return false;
            }

            options->irOutputPath = value;
        }
        else if (strncmp(argument, "-O", 2) == 0)
        {
            if (!reduct_cli_parse_optimization(argument + 2, &options->optimizeFlags))
            {
                fprintf(stderr, "error: unknown optimization level '%s'\n", argument + 2);
                return false;
            }
        }
        else
        {
            fprintf(stderr, "error: unknown option '%s', try --help\n", argument);
            return false;
        }
    }

    return true;
}

static bool reduct_cli_validate_options(const reduct_cli_options_t* options)
{
    if (options->parseOnly && (options->disassemble || options->irOutputPath != NULL))
    {
        fprintf(stderr, "error: -p cannot be combined with -d or --ir\n");
        return false;
    }

    if (options->disassemble && options->irOutputPath != NULL)
    {
        fprintf(stderr, "error: -d cannot be combined with --ir\n");
        return false;
    }

    return true;
}

static void reduct_cli_add_search_path(reduct_t* reduct, const char* path, size_t length)
{
    if (length == 0)
    {
        return;
    }

    char* copy = (char*)malloc(length + 1);
    if (copy == NULL)
    {
        return;
    }

    memcpy(copy, path, length);
    copy[length] = '\0';
    reduct_module_add_path(reduct, copy);
    free(copy);
}

static void reduct_cli_add_environment_paths(reduct_t* reduct, const char* paths)
{
    size_t start = 0;

    for (size_t position = 0;; ++position)
    {
        const char separator = paths[position];
        if (separator == ':' || separator == ';' || separator == '\0')
        {
            reduct_cli_add_search_path(reduct, paths + start, position - start);
            start = position + 1;
        }

        if (separator == '\0')
        {
            return;
        }
    }
}

static void reduct_cli_apply_paths(reduct_t* reduct, const reduct_cli_options_t* options)
{
    const char* environment = getenv("REDUCT_PATH");
    if (environment != NULL)
    {
        reduct_cli_add_environment_paths(reduct, environment);
    }

    for (size_t index = 0; index < options->includePathCount; ++index)
    {
        reduct_module_add_path(reduct, options->includePaths[index]);
    }

#if defined(__linux__) || defined(__APPLE__)
    reduct_module_add_path(reduct, "/usr/local/lib/reduct");
    reduct_module_add_path(reduct, "/usr/lib/reduct");
    reduct_module_add_path(reduct, "/lib/reduct");
#endif
}

static char* reduct_cli_read_stdin(size_t* length)
{
    size_t capacity = 0x1000;
    size_t used = 0;
    char* buffer = (char*)malloc(capacity);
    if (buffer == NULL)
    {
        return NULL;
    }

    for (;;)
    {
        if (used == capacity)
        {
            capacity *= 2;
            char* resized = (char*)realloc(buffer, capacity);
            if (resized == NULL)
            {
                free(buffer);
                return NULL;
            }

            buffer = resized;
        }

        const size_t count = fread(buffer + used, 1, capacity - used, stdin);
        used += count;
        if (count == 0)
        {
            break;
        }
    }

    if (ferror(stdin))
    {
        free(buffer);
        return NULL;
    }

    *length = used;
    return buffer;
}

static bool reduct_cli_print_value(reduct_t* reduct, reduct_handle_t handle)
{
    char* text = reduct_stringify_alloc(reduct, handle);
    if (text == NULL)
    {
        fprintf(stderr, "error: out of memory\n");
        return false;
    }

    printf("%s\n", text);
    free(text);
    return true;
}

static bool reduct_cli_write_ir(reduct_t* reduct, reduct_handle_t node, const char* path)
{
    FILE* file = fopen(path, "w");
    if (file == NULL)
    {
        fprintf(stderr, "error: could not open '%s' for writing\n", path);
        return false;
    }

    reduct_dump_rvsdg(reduct, node, file);
    fclose(file);
    return true;
}

static double reduct_cli_seconds(void)
{
#if defined(_WIN32)
    LARGE_INTEGER frequency;
    LARGE_INTEGER counter;

    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1000000000.0;
#endif
}

static int reduct_cli_execute(reduct_t* reduct, const reduct_cli_options_t* options, const char* source,
    size_t sourceLength)
{
    const double start = reduct_cli_seconds();
    reduct_handle_t ast = REDUCT_HANDLE_NIL(reduct);

    if (options->source == REDUCT_CLI_SOURCE_EXPRESSION)
    {
        ast = reduct_parse(reduct, options->expression, strlen(options->expression), "<eval>");
    }
    else if (options->source == REDUCT_CLI_SOURCE_FILE)
    {
        ast = reduct_parse_file(reduct, options->path);
    }
    else
    {
        ast = reduct_parse(reduct, source, sourceLength, "<stdin>");
    }

    const double parsed = reduct_cli_seconds();

    double compileSeconds = -1.0;
    double evaluateSeconds = -1.0;
    int status = 0;

    if (options->parseOnly)
    {
        status = reduct_cli_print_value(reduct, ast) ? 0 : 1;
    }
    else
    {
        reduct_stdlib_register(reduct, REDUCT_STDLIB_ALL);

        reduct_handle_t node = reduct_build(reduct, ast);
        reduct_optimize(reduct, node, options->optimizeFlags);

        if (options->irOutputPath != NULL)
        {
            compileSeconds = reduct_cli_seconds() - parsed;
            status = reduct_cli_write_ir(reduct, node, options->irOutputPath) ? 0 : 1;
        }
        else
        {
            reduct_handle_t function = reduct_emit(reduct, node);
            compileSeconds = reduct_cli_seconds() - parsed;

            if (options->disassemble)
            {
                reduct_dump_function(reduct, function, stdout);
            }
            else
            {
                const double emitted = reduct_cli_seconds();
                reduct_handle_t value = reduct_eval(reduct, function);
                evaluateSeconds = reduct_cli_seconds() - emitted;

                if (!options->silent)
                {
                    status = reduct_cli_print_value(reduct, value) ? 0 : 1;
                }
            }
        }
    }

    if (options->time)
    {
        reduct_cli_report_timings(parsed - start, compileSeconds, evaluateSeconds);
    }

    return status;
}

static int reduct_cli_run(int argc, char** argv, reduct_cli_options_t* options)
{
    if (!reduct_cli_parse_options(argc, argv, options))
    {
        return 1;
    }

    if (options->help)
    {
        reduct_cli_print_usage(stdout, argv[0]);
        return 0;
    }

    if (options->version)
    {
        printf("Reduct %s\n", REDUCT_FULL_VERSION_STRING);
        return 0;
    }

    if (!reduct_cli_validate_options(options))
    {
        return 1;
    }

    if (options->source == REDUCT_CLI_SOURCE_NONE)
    {
        reduct_cli_print_usage(stderr, argv[0]);
        return 1;
    }

    char* source = NULL;
    size_t sourceLength = 0;
    if (options->source == REDUCT_CLI_SOURCE_STDIN)
    {
        source = reduct_cli_read_stdin(&sourceLength);
        if (source == NULL)
        {
            fprintf(stderr, "error: could not read standard input\n");
            return 1;
        }
    }

    reduct_t* reduct = reduct_new();
    if (reduct == NULL)
    {
        fprintf(stderr, "error: out of memory\n");
        free(source);
        return 1;
    }

    int result = 1;
    reduct_error_t error = REDUCT_ERROR();
    REDUCT_ERROR_TRY(reduct, &error)
    {
        reduct_cli_apply_paths(reduct, options);
        reduct_args_set(reduct, (size_t)(argc - options->argumentStart), argv + options->argumentStart);
        result = reduct_cli_execute(reduct, options, source, sourceLength);
    }

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        reduct_error_print(&error, stderr);

        if (options->optimizeFlags != REDUCT_OPTIMIZE_NONE)
        {
            fprintf(stderr, "note: optimizations are enabled; try running with -O0 for more information\n");
        }

        result = 1;
    }

    free(source);
    reduct_free(reduct);
    return result;
}

int main(int argc, char** argv)
{
    reduct_cli_options_t options;
    memset(&options, 0, sizeof(options));
    options.optimizeFlags = REDUCT_OPTIMIZE_O3;

    const size_t slots = argc > 1 ? (size_t)argc : 1;
    options.includePaths = (const char**)calloc(slots, sizeof(*options.includePaths));
    if (options.includePaths == NULL)
    {
        fprintf(stderr, "error: out of memory\n");
        return 1;
    }

    const int result = reduct_cli_run(argc, argv, &options);

    free(options.includePaths);
    return result;
}
