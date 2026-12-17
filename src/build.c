#include "reduct/error.h"
#include "reduct/inst.h"
#include <reduct/build.h>
#include <reduct/core.h>
#include <reduct/handle.h>
#include <reduct/rvsdg.h>
#include <reduct/standard.h>

typedef struct reduct_builder_local
{
    reduct_string_t* key;
    reduct_rvsdg_origin_t* value;
} reduct_builder_local_t;

typedef struct reduct_builder_scope
{
    reduct_builder_local_t locals[REDUCT_REGISTER_MAX];
    uint64_t localAmount;
    reduct_rvsdg_region_t* region;
    struct reduct_builder_scope* parent;
    reduct_rvsdg_node_t* lambdaNode;
} reduct_builder_scope_t;

typedef struct reduct_builder_import
{
    reduct_handle_t path;
    reduct_rvsdg_origin_t* value;
} reduct_builder_import_t;

typedef struct reduct_builder
{
    reduct_t* reduct;
    reduct_item_t* lastItem;
    reduct_builder_scope_t* scope;
    reduct_builder_import_t* imports;
    size_t importCount;
    size_t importCapacity;
    reduct_string_t* eString;
    reduct_string_t* piString;
    reduct_string_t* noneString;
    reduct_string_t* trueString;
    reduct_string_t* falseString;
} reduct_builder_t;

#define REDUCT_BUILD_ERROR(_builder, _handle, ...) \
    do \
    { \
        reduct_site_t __site = reduct_handle_get_site(_handle); \
        if (reduct_site_is_none(__site)) \
        { \
            __site = reduct_site_from_item((_builder)->lastItem); \
        } \
        reduct_error_raise((_builder)->reduct, __site, REDUCT_ERROR_TYPE_COMPILE, __VA_ARGS__); \
    } while (0)

#define REDUCT_BUILD_ERROR_LAST(_builder, ...) \
    REDUCT_BUILD_ERROR((_builder), REDUCT_HANDLE_FROM_ITEM((_builder)->lastItem), __VA_ARGS__)

#define REDUCT_BUILD_ERROR_ASSERT(_builder, _expr, ...) \
    do \
    { \
        if (REDUCT_UNLIKELY(!(_expr))) \
        { \
            REDUCT_BUILD_ERROR_LAST((_builder), __VA_ARGS__); \
        } \
    } while (0)

#define REDUCT_BUILDER_RESOLVE_ORIGIN_MAX_DEPTH 128

static reduct_rvsdg_origin_t* reduct_build_handle(reduct_builder_t* builder, reduct_handle_t handle);
static reduct_rvsdg_origin_t* reduct_build_generic_list(reduct_builder_t* builder, reduct_handle_t list,
    uint32_t startIdx, reduct_opcode_t op);
static reduct_rvsdg_origin_t* reduct_build_generic_block(reduct_builder_t* builder, reduct_handle_t list,
    uint32_t startIdx);

static inline reduct_rvsdg_origin_t* reduct_build_constant_in(reduct_builder_t* builder, reduct_rvsdg_region_t* region,
    reduct_handle_t value)
{
    return reduct_rvsdg_node_new_simple_constant(builder->reduct, region, value)->output;
}

static inline reduct_rvsdg_origin_t* reduct_build_constant(reduct_builder_t* builder, reduct_handle_t value)
{
    return reduct_build_constant_in(builder, builder->scope->region, value);
}

static inline reduct_rvsdg_origin_t* reduct_build_unary(reduct_builder_t* builder, reduct_opcode_t opcode,
    reduct_rvsdg_origin_t* operand)
{
    return reduct_rvsdg_node_new_simple_unary(builder->reduct, builder->scope->region, opcode, operand)->output;
}

static inline reduct_rvsdg_origin_t* reduct_build_binary(reduct_builder_t* builder, reduct_opcode_t opcode,
    reduct_rvsdg_origin_t* left, reduct_rvsdg_origin_t* right)
{
    return reduct_rvsdg_node_new_simple_binary(builder->reduct, builder->scope->region, opcode, left, right)->output;
}

static reduct_rvsdg_node_t* reduct_build_gamma(reduct_builder_t* builder, reduct_rvsdg_origin_t* predicate)
{
    reduct_rvsdg_node_t* gamma = reduct_rvsdg_node_new_gamma(builder->reduct, builder->scope->region);
    reduct_rvsdg_edge_connect(builder->reduct, predicate, reduct_rvsdg_node_input(gamma, 0));
    return gamma;
}

static reduct_rvsdg_origin_t* reduct_build_call(reduct_builder_t* builder, reduct_rvsdg_origin_t* callable,
    reduct_list_t* list, uint32_t startIndex)
{
    reduct_rvsdg_node_t* call = reduct_rvsdg_node_new_call(builder->reduct, builder->scope->region, callable);
    for (uint32_t i = startIndex; i < list->length; i++)
    {
        reduct_rvsdg_node_connect_input(builder->reduct, call, reduct_build_handle(builder, list->handles[i]));
    }
    return call->output;
}

static inline reduct_builder_local_t* reduct_builder_add_local_to_scope(reduct_builder_t* builder,
    reduct_builder_scope_t* scope, struct reduct_string* key, reduct_rvsdg_origin_t* value)
{
    assert(builder != NULL);
    assert(key != NULL);
    assert(scope != NULL);

    key = reduct_string_ensure_interned(builder->reduct, key);
    for (size_t i = 0; i < scope->localAmount; i++)
    {
        if (scope->locals[i].key == key)
        {
            scope->locals[i].value = value;
            return &scope->locals[i];
        }
    }

    if (scope->localAmount == REDUCT_REGISTER_MAX)
    {
        REDUCT_BUILD_ERROR_LAST(builder, "too many local variables in scope, limit is %d", REDUCT_REGISTER_MAX);
    }

    reduct_builder_local_t* local = &scope->locals[scope->localAmount++];
    local->key = key;
    local->value = value;
    return local;
}

static inline reduct_builder_local_t* reduct_builder_add_local(reduct_builder_t* builder, struct reduct_string* key,
    reduct_rvsdg_origin_t* value)
{
    return reduct_builder_add_local_to_scope(builder, builder->scope, key, value);
}

static inline void reduct_builder_enter_scope(reduct_builder_t* builder, reduct_builder_scope_t* scope,
    struct reduct_rvsdg_region* region, struct reduct_rvsdg_node* lambdaNode)
{
    assert(builder != NULL);
    assert(scope != NULL);

    memset(scope, 0, sizeof(reduct_builder_scope_t));
    scope->region = region;
    scope->parent = builder->scope;
    scope->lambdaNode = lambdaNode != NULL ? lambdaNode : builder->scope->lambdaNode;
    builder->scope = scope;
}

static inline void reduct_builder_exit_scope(reduct_builder_t* builder)
{
    assert(builder != NULL);
    assert(builder->scope != NULL);
    builder->scope = builder->scope->parent;
}

static reduct_rvsdg_origin_t* reduct_builder_resolve_origin(reduct_builder_t* builder, reduct_builder_scope_t* scope,
    reduct_rvsdg_origin_t* origin)
{
    assert(builder != NULL);
    assert(scope != NULL);
    assert(origin != NULL);

    if (reduct_rvsdg_origin_region(origin) == scope->region)
    {
        return origin;
    }

    if (scope->parent == NULL)
    {
        return origin;
    }

    reduct_rvsdg_origin_t* outerValue = reduct_builder_resolve_origin(builder, scope->parent, origin);

    reduct_rvsdg_region_t* chain[REDUCT_BUILDER_RESOLVE_ORIGIN_MAX_DEPTH];
    int32_t depth = 0;
    reduct_rvsdg_region_t* curr = scope->region;
    reduct_rvsdg_region_t* target = scope->parent->region;

    while (curr != NULL && curr != target)
    {
        assert(depth < REDUCT_BUILDER_RESOLVE_ORIGIN_MAX_DEPTH);
        chain[depth++] = curr;
        curr = reduct_rvsdg_region_parent(curr);
    }

    reduct_rvsdg_origin_t* val = outerValue;
    for (int32_t i = depth - 1; i >= 0; i--)
    {
        val = reduct_rvsdg_region_lift_origin(builder->reduct, chain[i], val);
    }

    return val;
}

static reduct_builder_local_t* reduct_builder_resolve_local(reduct_builder_t* builder, reduct_builder_scope_t* scope,
    struct reduct_string* key)
{
    assert(builder != NULL);
    assert(scope != NULL);
    assert(key != NULL);

    key = reduct_string_ensure_interned(builder->reduct, key);
    for (size_t i = 0; i < scope->localAmount; i++)
    {
        if (scope->locals[i].key == key)
        {
            return &scope->locals[i];
        }
    }

    if (scope->parent == NULL)
    {
        return NULL;
    }

    reduct_builder_local_t* outer = reduct_builder_resolve_local(builder, scope->parent, key);
    if (outer == NULL)
    {
        return NULL;
    }

    if (outer->value == NULL)
    {
        reduct_rvsdg_node_t* lambda = scope->lambdaNode;

        if (!reduct_rvsdg_node_is_inside_phi(lambda))
        {
            reduct_rvsdg_node_phi_wrap_lambda(builder->reduct, lambda);
        }

        reduct_rvsdg_node_t* phi = lambda->region->node;

        reduct_rvsdg_origin_t* callable = reduct_builder_resolve_origin(builder, scope, phi->output);
        return reduct_builder_add_local_to_scope(builder, scope, key, callable);
    }

    reduct_rvsdg_origin_t* resultArg = reduct_builder_resolve_origin(builder, scope, outer->value);
    return reduct_builder_add_local_to_scope(builder, scope, key, resultArg);
}

static reduct_rvsdg_origin_t* reduct_build_variadic_op(reduct_builder_t* builder, reduct_list_t* list,
    reduct_opcode_t op)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, list->length >= 2, "operator: expected at least 1 argument");
    reduct_rvsdg_origin_t* acc = reduct_build_handle(builder, list->handles[1]);

    if (list->length == 2)
    {
        if (op == REDUCT_OPCODE_SUB)
        {
            reduct_rvsdg_origin_t* zero = reduct_build_constant(builder, REDUCT_HANDLE_FROM_NUMBER(0.0));
            return reduct_build_binary(builder, REDUCT_OPCODE_SUB, zero, acc);
        }
        if (op == REDUCT_OPCODE_DIV)
        {
            reduct_rvsdg_origin_t* one = reduct_build_constant(builder, REDUCT_HANDLE_FROM_NUMBER(1.0));
            return reduct_build_binary(builder, REDUCT_OPCODE_DIV, one, acc);
        }
        return acc;
    }

    for (size_t i = 2; i < list->length; i++)
    {
        acc = reduct_build_binary(builder, op, acc, reduct_build_handle(builder, list->handles[i]));
    }
    return acc;
}

static reduct_rvsdg_origin_t* reduct_build_quote(reduct_builder_t* builder, reduct_list_t* list)
{
    assert(builder != NULL);
    assert(list != NULL);

    REDUCT_BUILD_ERROR_ASSERT(builder, list->length == 2, "quote: expected 1 argument, got %zu",
        (size_t)list->length - 1);

    return reduct_build_constant(builder, list->handles[1]);
}

static reduct_rvsdg_origin_t* reduct_build_recur(reduct_builder_t* builder, reduct_list_t* list)
{
    reduct_rvsdg_node_t* lambda = builder->scope->lambdaNode;
    if (!reduct_rvsdg_node_is_inside_phi(lambda))
    {
        reduct_rvsdg_node_phi_wrap_lambda(builder->reduct, lambda);
    }

    reduct_rvsdg_node_t* phi = lambda->region->node;
    reduct_rvsdg_origin_t* callable = reduct_builder_resolve_origin(builder, builder->scope, phi->output);

    return reduct_build_call(builder, callable, list, 1);
}

static reduct_handle_t reduct_build_list_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    return REDUCT_HANDLE_CREATE_HANDLES(reduct, argc, argv);
}

static reduct_rvsdg_origin_t* reduct_build_list(reduct_builder_t* builder, reduct_list_t* list)
{
    return reduct_build_generic_list(builder, REDUCT_HANDLE_FROM_LIST(list), 1, REDUCT_OPCODE_LIST);
}

static reduct_rvsdg_origin_t* reduct_build_do(reduct_builder_t* builder, reduct_list_t* list)
{
    return reduct_build_generic_block(builder, REDUCT_HANDLE_FROM_LIST(list), 1);
}

static reduct_rvsdg_origin_t* reduct_build_lambda(reduct_builder_t* builder, reduct_list_t* list)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, list->length >= 3, "lambda: expected 2 arguments, got %zu",
        (size_t)list->length - 1);

    reduct_handle_t args = list->handles[1];
    REDUCT_BUILD_ERROR_ASSERT(builder, REDUCT_HANDLE_IS_LIST(args), "lambda: parameter list must be a list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(args));

    reduct_rvsdg_node_t* lambda = reduct_rvsdg_node_new_lambda(builder->reduct, builder->scope->region);
    REDUCT_RVSDG_NODE_TO_ITEM(lambda)->site = REDUCT_LIST_TO_ITEM(list)->site;

    reduct_builder_scope_t scope;
    reduct_builder_enter_scope(builder, &scope, lambda->firstRegion, lambda);

    reduct_list_t* argsList = REDUCT_HANDLE_TO_LIST(args);
    for (size_t i = 0; i < argsList->length; i++)
    {
        reduct_handle_t param = argsList->handles[i];
        REDUCT_BUILD_ERROR_ASSERT(builder, REDUCT_HANDLE_IS_STRING(param), "lambda: parameter must be a string, got %s",
            REDUCT_HANDLE_GET_TYPE_STRING(param));

        reduct_rvsdg_origin_t* value = reduct_rvsdg_region_add_argument(builder->reduct, lambda->firstRegion);

        reduct_string_t* key = REDUCT_HANDLE_TO_STRING(param);
        if (key->length > 0 && key->chars[0] == '*')
        {
            lambda->flags |= REDUCT_RVSDG_NODE_FLAGS_LAMBDA_VARIADIC;
            reduct_string_t* nameOnly = reduct_string_substr(builder->reduct, key, 1, key->length - 1);
            nameOnly = reduct_string_ensure_interned(builder->reduct, nameOnly);
            reduct_builder_add_local(builder, nameOnly, value);
        }

        reduct_builder_add_local(builder, key, value);
    }

    reduct_rvsdg_origin_t* origin = reduct_build_generic_block(builder, REDUCT_HANDLE_FROM_LIST(list), 2);
    reduct_rvsdg_edge_connect(builder->reduct, origin, lambda->firstRegion->result);

    reduct_builder_exit_scope(builder);

    if (reduct_rvsdg_node_is_inside_phi(lambda))
    {
        return lambda->region->node->output;
    }

    return lambda->output;
}

static reduct_rvsdg_origin_t* reduct_build_thread(reduct_builder_t* builder, reduct_list_t* list)
{
    assert(builder != NULL);
    assert(list != NULL);

    REDUCT_BUILD_ERROR_ASSERT(builder, list->length >= 2, "->: expected at least 1 argument, got %zu",
        (size_t)list->length - 1);

    reduct_handle_t current = list->handles[1];
    for (size_t i = 2; i < list->length; i++)
    {
        reduct_list_t* next;
        reduct_handle_t step = list->handles[i];
        if (REDUCT_HANDLE_IS_STRING(step))
        {
            next = reduct_list_new(builder->reduct, 2);
            reduct_item_t* nextItem = REDUCT_LIST_TO_ITEM(next);
            reduct_item_t* stepItem = REDUCT_HANDLE_TO_ITEM(step);

            nextItem->site = stepItem->site;

            next->handles[0] = step;
            next->handles[1] = current;

            current = REDUCT_HANDLE_FROM_LIST(next);
        }
        else if (REDUCT_HANDLE_IS_LIST(step))
        {
            reduct_list_t* stepList = REDUCT_HANDLE_TO_LIST(step);
            REDUCT_BUILD_ERROR_ASSERT(builder, stepList->length > 0, "->: step cannot be an empty list");

            next = reduct_list_new(builder->reduct, stepList->length + 1);
            reduct_item_t* nextItem = REDUCT_LIST_TO_ITEM(next);
            reduct_item_t* stepItem = REDUCT_HANDLE_TO_ITEM(step);

            nextItem->site = stepItem->site;

            next->handles[0] = stepList->handles[0];
            next->handles[1] = current;
            if (stepList->length > 1)
            {
                memcpy(next->handles + 2, stepList->handles + 1, (stepList->length - 1) * sizeof(reduct_handle_t));
            }

            current = REDUCT_HANDLE_FROM_LIST(next);
        }
        else
        {
            REDUCT_BUILD_ERROR(builder, step, "->: expected string or list step, got %s",
                REDUCT_HANDLE_GET_TYPE_STRING(step));
        }

        current = REDUCT_HANDLE_FROM_LIST(next);
    }

    return reduct_build_handle(builder, current);
}

static reduct_rvsdg_origin_t* reduct_build_def(reduct_builder_t* builder, reduct_list_t* list)
{
    assert(builder != NULL);
    assert(list != NULL);

    REDUCT_BUILD_ERROR_ASSERT(builder, list->length == 3, "def: expected 2 arguments, got %zu",
        (size_t)list->length - 1);

    reduct_handle_t name = list->handles[1];
    REDUCT_BUILD_ERROR_ASSERT(builder, REDUCT_HANDLE_IS_STRING(name), "def: first argument must be a symbol, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(name));

    reduct_builder_local_t* local = reduct_builder_add_local(builder, REDUCT_HANDLE_TO_STRING(name), NULL);
    local->value = reduct_build_handle(builder, list->handles[2]);
    return local->value;
}

static reduct_rvsdg_origin_t* reduct_build_import(reduct_builder_t* builder, reduct_list_t* list)
{
    assert(builder != NULL);
    assert(list != NULL);

    REDUCT_BUILD_ERROR_ASSERT(builder, list->length >= 2 && list->length <= 4,
        "import: expected 1, 2, or 3 arguments, got %zu", (size_t)list->length - 1);

    reduct_handle_t path = list->handles[1];
    reduct_handle_t compiler = (list->length >= 3) ? list->handles[2] : REDUCT_HANDLE_NONE();
    reduct_handle_t compilerArgs = (list->length == 4) ? list->handles[3] : REDUCT_HANDLE_NONE();

    for (size_t i = 0; i < builder->importCount; i++)
    {
        if (reduct_handle_is_equal(builder->reduct, builder->imports[i].path, path) &&
            reduct_rvsdg_origin_region(builder->imports[i].value) == builder->scope->region)
        {
            return builder->imports[i].value;
        }
    }

    reduct_handle_t ast = reduct_module_import(builder->reduct, path, compiler, compilerArgs);

    reduct_builder_scope_t scope;
    reduct_builder_enter_scope(builder, &scope, builder->scope->region, builder->scope->lambdaNode);
    reduct_rvsdg_origin_t* origin = reduct_build_generic_block(builder, ast, 0);
    reduct_builder_exit_scope(builder);

    if (builder->importCount == builder->importCapacity)
    {
        size_t newCapacity = builder->importCapacity == 0 ? 16 : builder->importCapacity * 2;
        reduct_builder_import_t* newImports =
            (reduct_builder_import_t*)realloc(builder->imports, newCapacity * sizeof(reduct_builder_import_t));
        if (newImports == NULL)
        {
            REDUCT_ERROR_THROW(builder->reduct, "out of memory");
        }
        builder->imports = newImports;
        builder->importCapacity = newCapacity;
    }

    builder->imports[builder->importCount].path = path;
    builder->imports[builder->importCount].value = origin;
    builder->importCount++;

    return origin;
}

static reduct_rvsdg_origin_t* reduct_build_if(reduct_builder_t* builder, reduct_list_t* list)
{
    assert(builder != NULL);
    assert(list != NULL);

    REDUCT_BUILD_ERROR_ASSERT(builder, list->length == 3 || list->length == 4, "if: expected 2 or 3 arguments, got %zu",
        (size_t)list->length - 1);

    reduct_handle_t cond = list->handles[1];
    reduct_handle_t then = list->handles[2];
    reduct_handle_t els = (list->length == 4) ? list->handles[3] : REDUCT_HANDLE_NONE();

    reduct_rvsdg_origin_t* condOrigin = reduct_build_handle(builder, cond);
    reduct_rvsdg_node_t* gamma = reduct_build_gamma(builder, condOrigin);

    reduct_rvsdg_region_t* elseRegion = reduct_rvsdg_node_gamma_region(gamma, false);
    reduct_rvsdg_region_t* thenRegion = reduct_rvsdg_node_gamma_region(gamma, true);

    {
        reduct_builder_scope_t scope;
        reduct_builder_enter_scope(builder, &scope, elseRegion, NULL);

        reduct_rvsdg_origin_t* result = reduct_build_handle(builder, els);
        reduct_rvsdg_edge_connect(builder->reduct, result, elseRegion->result);
        reduct_builder_exit_scope(builder);
    }

    {
        reduct_builder_scope_t scope;
        reduct_builder_enter_scope(builder, &scope, thenRegion, NULL);

        reduct_rvsdg_origin_t* result = reduct_build_handle(builder, then);
        reduct_rvsdg_edge_connect(builder->reduct, result, thenRegion->result);
        reduct_builder_exit_scope(builder);
    }

    return gamma->output;
}

static reduct_list_t* reduct_build_get_pair(reduct_builder_t* builder, reduct_handle_t handle, const char* name)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, REDUCT_HANDLE_IS_LIST(handle), "%s: clause must be a list", name);
    reduct_list_t* pair = REDUCT_HANDLE_TO_LIST(handle);
    REDUCT_BUILD_ERROR_ASSERT(builder, pair->length == 2, "%s: clause must have 2 items", name);
    return pair;
}

static reduct_rvsdg_origin_t* reduct_build_not(reduct_builder_t* builder, reduct_list_t* list)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, list->length == 2, "not: expected 1 argument");
    reduct_rvsdg_origin_t* arg = reduct_build_handle(builder, list->handles[1]);

    reduct_rvsdg_node_t* gamma = reduct_build_gamma(builder, arg);

    reduct_rvsdg_region_t* falsyRegion = reduct_rvsdg_node_gamma_region(gamma, false);
    reduct_rvsdg_region_t* truthyRegion = reduct_rvsdg_node_gamma_region(gamma, true);

    reduct_rvsdg_edge_connect(builder->reduct, reduct_build_constant_in(builder, falsyRegion, REDUCT_HANDLE_TRUE()),
        falsyRegion->result);
    reduct_rvsdg_edge_connect(builder->reduct, reduct_build_constant_in(builder, truthyRegion, REDUCT_HANDLE_FALSE()),
        truthyRegion->result);

    return gamma->output;
}

static reduct_rvsdg_origin_t* reduct_build_generic_and_or(reduct_builder_t* builder, reduct_list_t* list, size_t index,
    bool isOr)
{
    reduct_rvsdg_origin_t* current = reduct_build_handle(builder, list->handles[index]);
    if (index == list->length - 1)
    {
        return current;
    }

    reduct_rvsdg_node_t* gamma = reduct_build_gamma(builder, current);

    reduct_rvsdg_region_t* falsyRegion = reduct_rvsdg_node_gamma_region(gamma, false);
    reduct_rvsdg_region_t* truthyRegion = reduct_rvsdg_node_gamma_region(gamma, true);

    if (!isOr)
    {
        {
            reduct_builder_scope_t scope;
            reduct_builder_enter_scope(builder, &scope, falsyRegion, NULL);
            reduct_rvsdg_edge_connect(builder->reduct, reduct_builder_resolve_origin(builder, &scope, current),
                falsyRegion->result);
            reduct_builder_exit_scope(builder);
        }
        {
            reduct_builder_scope_t scope;
            reduct_builder_enter_scope(builder, &scope, truthyRegion, NULL);
            reduct_rvsdg_origin_t* res = reduct_build_generic_and_or(builder, list, index + 1, false);
            reduct_rvsdg_edge_connect(builder->reduct, res, truthyRegion->result);
            reduct_builder_exit_scope(builder);
        }
    }
    else
    {
        {
            reduct_builder_scope_t scope;
            reduct_builder_enter_scope(builder, &scope, falsyRegion, NULL);
            reduct_rvsdg_origin_t* res = reduct_build_generic_and_or(builder, list, index + 1, true);
            reduct_rvsdg_edge_connect(builder->reduct, res, falsyRegion->result);
            reduct_builder_exit_scope(builder);
        }
        {
            reduct_builder_scope_t scope;
            reduct_builder_enter_scope(builder, &scope, truthyRegion, NULL);
            reduct_rvsdg_edge_connect(builder->reduct, reduct_builder_resolve_origin(builder, &scope, current),
                truthyRegion->result);
            reduct_builder_exit_scope(builder);
        }
    }

    return gamma->output;
}

static reduct_rvsdg_origin_t* reduct_build_and(reduct_builder_t* builder, reduct_list_t* list)
{
    if (list->length == 1)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_TRUE());
    }
    return reduct_build_generic_and_or(builder, list, 1, false);
}

static reduct_rvsdg_origin_t* reduct_build_or(reduct_builder_t* builder, reduct_list_t* list)
{
    if (list->length == 1)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_FALSE());
    }
    return reduct_build_generic_and_or(builder, list, 1, true);
}

static reduct_rvsdg_origin_t* reduct_build_bit_not(reduct_builder_t* builder, reduct_list_t* list)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, list->length == 2, "~: expected 1 argument");
    return reduct_build_unary(builder, REDUCT_OPCODE_BNOT, reduct_build_handle(builder, list->handles[1]));
}

static reduct_rvsdg_origin_t* reduct_build_inc(reduct_builder_t* builder, reduct_list_t* list)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, list->length == 2, "++: expected 1 argument");
    reduct_rvsdg_origin_t* arg = reduct_build_handle(builder, list->handles[1]);
    reduct_rvsdg_origin_t* one = reduct_build_constant(builder, REDUCT_HANDLE_FROM_NUMBER(1.0));
    return reduct_build_binary(builder, REDUCT_OPCODE_ADD, arg, one);
}

static reduct_rvsdg_origin_t* reduct_build_dec(reduct_builder_t* builder, reduct_list_t* list)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, list->length == 2, "--: expected 1 argument");
    reduct_rvsdg_origin_t* arg = reduct_build_handle(builder, list->handles[1]);
    reduct_rvsdg_origin_t* one = reduct_build_constant(builder, REDUCT_HANDLE_FROM_NUMBER(1.0));
    return reduct_build_binary(builder, REDUCT_OPCODE_SUB, arg, one);
}

static reduct_rvsdg_origin_t* reduct_build_comparison_internal(reduct_builder_t* builder, reduct_list_t* list,
    size_t index, reduct_opcode_t op, reduct_rvsdg_origin_t* left)
{
    reduct_rvsdg_origin_t* right = reduct_build_handle(builder, list->handles[index]);
    reduct_rvsdg_origin_t* cmp = reduct_build_binary(builder, op, left, right);

    if (index == list->length - 1)
    {
        return cmp;
    }

    reduct_rvsdg_node_t* gamma = reduct_build_gamma(builder, cmp);
    reduct_rvsdg_region_t* falsyRegion = reduct_rvsdg_node_gamma_region(gamma, false);
    reduct_rvsdg_region_t* truthyRegion = reduct_rvsdg_node_gamma_region(gamma, true);

    reduct_rvsdg_edge_connect(builder->reduct, reduct_build_constant_in(builder, falsyRegion, REDUCT_HANDLE_FALSE()),
        falsyRegion->result);

    {
        reduct_builder_scope_t scope;
        reduct_builder_enter_scope(builder, &scope, truthyRegion, NULL);
        reduct_rvsdg_origin_t* next = reduct_build_comparison_internal(builder, list, index + 1, op,
            reduct_builder_resolve_origin(builder, &scope, right));
        reduct_rvsdg_edge_connect(builder->reduct, next, truthyRegion->result);
        reduct_builder_exit_scope(builder);
    }

    return gamma->output;
}

static reduct_rvsdg_origin_t* reduct_build_chained_comparison(reduct_builder_t* builder, reduct_list_t* list,
    reduct_opcode_t op)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, list->length >= 3, "comparison: expected at least 2 arguments");
    reduct_rvsdg_origin_t* left = reduct_build_handle(builder, list->handles[1]);
    return reduct_build_comparison_internal(builder, list, 2, op, left);
}

static reduct_rvsdg_origin_t* reduct_build_cond_internal(reduct_builder_t* builder, reduct_list_t* list, size_t index)
{
    if (index == list->length)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_NONE());
    }

    reduct_list_t* pair = reduct_build_get_pair(builder, list->handles[index], "cond");
    reduct_rvsdg_origin_t* cond = reduct_build_handle(builder, pair->handles[0]);

    reduct_rvsdg_node_t* gamma = reduct_build_gamma(builder, cond);
    reduct_rvsdg_region_t* falsyRegion = reduct_rvsdg_node_gamma_region(gamma, false);
    reduct_rvsdg_region_t* truthyRegion = reduct_rvsdg_node_gamma_region(gamma, true);

    {
        reduct_builder_scope_t scope;
        reduct_builder_enter_scope(builder, &scope, falsyRegion, NULL);
        reduct_rvsdg_origin_t* res = reduct_build_cond_internal(builder, list, index + 1);
        reduct_rvsdg_edge_connect(builder->reduct, res, falsyRegion->result);
        reduct_builder_exit_scope(builder);
    }

    {
        reduct_builder_scope_t scope;
        reduct_builder_enter_scope(builder, &scope, truthyRegion, NULL);
        reduct_rvsdg_origin_t* res = reduct_build_handle(builder, pair->handles[1]);
        reduct_rvsdg_edge_connect(builder->reduct, res, truthyRegion->result);
        reduct_builder_exit_scope(builder);
    }

    return gamma->output;
}

static reduct_rvsdg_origin_t* reduct_build_cond(reduct_builder_t* builder, reduct_list_t* list)
{
    return reduct_build_cond_internal(builder, list, 1);
}

static reduct_rvsdg_origin_t* reduct_build_match_internal(reduct_builder_t* builder, reduct_list_t* list, size_t index,
    reduct_rvsdg_origin_t* target)
{
    if (index == list->length - 1)
    {
        return reduct_build_handle(builder, list->handles[index]);
    }

    reduct_list_t* pair = reduct_build_get_pair(builder, list->handles[index], "match");
    reduct_rvsdg_origin_t* caseVal = reduct_build_handle(builder, pair->handles[0]);

    reduct_rvsdg_origin_t* cmp = reduct_build_binary(builder, REDUCT_OPCODE_EQ, target, caseVal);

    reduct_rvsdg_node_t* gamma = reduct_build_gamma(builder, cmp);
    reduct_rvsdg_region_t* falsyRegion = reduct_rvsdg_node_gamma_region(gamma, false);
    reduct_rvsdg_region_t* truthyRegion = reduct_rvsdg_node_gamma_region(gamma, true);

    {
        reduct_builder_scope_t scope;
        reduct_builder_enter_scope(builder, &scope, falsyRegion, NULL);
        reduct_rvsdg_origin_t* res = reduct_build_match_internal(builder, list, index + 1,
            reduct_builder_resolve_origin(builder, &scope, target));
        reduct_rvsdg_edge_connect(builder->reduct, res, falsyRegion->result);
        reduct_builder_exit_scope(builder);
    }

    {
        reduct_builder_scope_t scope;
        reduct_builder_enter_scope(builder, &scope, truthyRegion, NULL);
        reduct_rvsdg_origin_t* res = reduct_build_handle(builder, pair->handles[1]);
        reduct_rvsdg_edge_connect(builder->reduct, res, truthyRegion->result);
        reduct_builder_exit_scope(builder);
    }

    return gamma->output;
}

static reduct_rvsdg_origin_t* reduct_build_match(reduct_builder_t* builder, reduct_list_t* list)
{
    REDUCT_BUILD_ERROR_ASSERT(builder, list->length >= 3, "match: expected at least target and one case");
    reduct_rvsdg_origin_t* target = reduct_build_handle(builder, list->handles[1]);
    return reduct_build_match_internal(builder, list, 2, target);
}

#define REDUCT_BUILD_NATIVE_ARITH(_name, _op, _identity) \
    static reduct_handle_t reduct_build_##_name##_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        if (argc == 0) \
        { \
            return REDUCT_HANDLE_FROM_NUMBER((double)_identity); \
        } \
        if (argc == 1) \
        { \
            reduct_handle_t res; \
            reduct_handle_t id = REDUCT_HANDLE_FROM_NUMBER((double)_identity); \
            REDUCT_HANDLE_ARITHMETIC_FAST(reduct, &res, id, argv[0], _op); \
            return res; \
        } \
        reduct_handle_t res = argv[0]; \
        for (size_t i = 1; i < argc; i++) \
        { \
            REDUCT_HANDLE_ARITHMETIC_FAST(reduct, &res, res, argv[i], _op); \
        } \
        return res; \
    }

#define REDUCT_BUILD_NATIVE_LOGIC(_name, _shortCircuitTruth) \
    static reduct_handle_t reduct_build_##_name##_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        REDUCT_UNUSED(reduct); \
        if (argc == 0) \
        { \
            return REDUCT_HANDLE_FROM_BOOL(!(_shortCircuitTruth)); \
        } \
        reduct_handle_t res = argv[0]; \
        for (size_t i = 0; i < argc; i++) \
        { \
            res = argv[i]; \
            if (REDUCT_HANDLE_IS_TRUTHY(res) == (_shortCircuitTruth)) \
            { \
                return res; \
            } \
        } \
        return res; \
    }

#define REDUCT_BUILD_NATIVE_BITWISE(_name, _op) \
    static reduct_handle_t reduct_build_##_name##_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        REDUCT_ERROR_ASSERT(reduct, argc >= 2, #_op ": expected at least 2 argument(s), got %zu", (size_t)argc); \
        int64_t res = (int64_t)reduct_handle_require_number(reduct, argv[0]); \
        for (size_t i = 1; i < argc; i++) \
        { \
            res _op## = (int64_t)reduct_handle_require_number(reduct, argv[i]); \
        } \
        return REDUCT_HANDLE_FROM_NUMBER((double)res); \
    }

#define REDUCT_BUILD_NATIVE_COMPARE(_name, _op) \
    static reduct_handle_t reduct_build_##_name##_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        if (argc < 2) \
        { \
            return REDUCT_HANDLE_TRUE(); \
        } \
        for (size_t i = 0; i < argc - 1; i++) \
        { \
            if (!(reduct_handle_compare(reduct, argv[i], argv[i + 1]) _op 0)) \
            { \
                return REDUCT_HANDLE_FALSE(); \
            } \
        } \
        return REDUCT_HANDLE_TRUE(); \
    }

REDUCT_BUILD_NATIVE_ARITH(add, +, 0)
REDUCT_BUILD_NATIVE_ARITH(mul, *, 1)
REDUCT_BUILD_NATIVE_ARITH(sub, -, 0)

REDUCT_BUILD_NATIVE_BITWISE(band, &)
REDUCT_BUILD_NATIVE_BITWISE(bor, |)
REDUCT_BUILD_NATIVE_BITWISE(bxor, ^)

REDUCT_BUILD_NATIVE_COMPARE(eq, ==)
REDUCT_BUILD_NATIVE_COMPARE(neq, !=)
REDUCT_BUILD_NATIVE_COMPARE(lt, <)
REDUCT_BUILD_NATIVE_COMPARE(le, <=)
REDUCT_BUILD_NATIVE_COMPARE(gt, >)
REDUCT_BUILD_NATIVE_COMPARE(ge, >=)

REDUCT_BUILD_NATIVE_LOGIC(and, false)
REDUCT_BUILD_NATIVE_LOGIC(or, true)

static reduct_handle_t reduct_build_div_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_ERROR_ASSERT(reduct, argc >= 1, "/: expected at least 1 argument(s), got %zu", (size_t)argc);
    if (argc == 1)
    {
        reduct_handle_t res;
        reduct_handle_t one = REDUCT_HANDLE_FROM_NUMBER(1.0);
        REDUCT_HANDLE_DIV_FAST(reduct, &res, one, argv[0]);
        return res;
    }
    reduct_handle_t res = argv[0];
    for (size_t i = 1; i < argc; i++)
    {
        REDUCT_HANDLE_DIV_FAST(reduct, &res, res, argv[i]);
    }
    return res;
}

static reduct_handle_t reduct_build_mod_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_ERROR_ASSERT(reduct, argc == 2, "%%: expected 2 argument(s), got %zu", (size_t)argc);
    reduct_handle_t result;
    REDUCT_HANDLE_MOD_FAST(reduct, &result, argv[0], argv[1]);
    return result;
}

static reduct_handle_t reduct_build_inc_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_ERROR_ASSERT(reduct, argc == 1, "++: expected 1 argument(s), got %zu", (size_t)argc);
    reduct_handle_t res;
    reduct_handle_t one = REDUCT_HANDLE_FROM_NUMBER(1.0);
    REDUCT_HANDLE_ARITHMETIC_FAST(reduct, &res, argv[0], one, +);
    return res;
}

static reduct_handle_t reduct_build_dec_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_ERROR_ASSERT(reduct, argc == 1, "--: expected 1 argument(s), got %zu", (size_t)argc);
    reduct_handle_t res;
    reduct_handle_t one = REDUCT_HANDLE_FROM_NUMBER(1.0);
    REDUCT_HANDLE_ARITHMETIC_FAST(reduct, &res, argv[0], one, -);
    return res;
}

static reduct_handle_t reduct_build_bnot_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_ERROR_ASSERT(reduct, argc == 1, "~: expected 1 argument(s), got %zu", (size_t)argc);
    return REDUCT_HANDLE_FROM_NUMBER((double)(~(int64_t)reduct_handle_require_number(reduct, argv[0])));
}

static reduct_handle_t reduct_build_shl_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_ERROR_ASSERT(reduct, argc == 2, "<<: expected 2 argument(s), got %zu", (size_t)argc);
    int64_t left = (int64_t)reduct_handle_require_number(reduct, argv[0]);
    int64_t right = (int64_t)reduct_handle_require_number(reduct, argv[1]);
    if (right < 0 || right >= REDUCT_HANDLE_NUMBER_WIDTH)
    {
        REDUCT_ERROR_THROW(reduct, "<<: shift amount must be 0-%lu, got %lld",
            (unsigned long)REDUCT_HANDLE_NUMBER_WIDTH, (long long)right);
    }
    return REDUCT_HANDLE_FROM_NUMBER((double)(left << right));
}

static reduct_handle_t reduct_build_shr_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_ERROR_ASSERT(reduct, argc == 2, ">>: expected 2 argument(s), got %zu", (size_t)argc);
    int64_t left = (int64_t)reduct_handle_require_number(reduct, argv[0]);
    int64_t right = (int64_t)reduct_handle_require_number(reduct, argv[1]);
    if (right < 0 || right >= REDUCT_HANDLE_NUMBER_WIDTH)
    {
        REDUCT_ERROR_THROW(reduct, ">>: shift amount must be 0-%lu, got %lld",
            (unsigned long)REDUCT_HANDLE_NUMBER_WIDTH - 1, (long long)right);
    }
    return REDUCT_HANDLE_FROM_NUMBER((double)(left >> right));
}

static reduct_handle_t reduct_build_not_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_ERROR_ASSERT(reduct, argc == 1, "not: expected 1 argument(s), got %zu", (size_t)argc);
    return REDUCT_HANDLE_FROM_BOOL(!REDUCT_HANDLE_IS_TRUTHY(argv[0]));
}

#define REDUCT_BUILD_INTRINSIC_VARIADIC(_name, _opcode) \
    static reduct_rvsdg_origin_t* reduct_build_##_name(reduct_builder_t* builder, reduct_list_t* list) \
    { \
        return reduct_build_variadic_op(builder, list, _opcode); \
    }

REDUCT_BUILD_INTRINSIC_VARIADIC(add, REDUCT_OPCODE_ADD)
REDUCT_BUILD_INTRINSIC_VARIADIC(sub, REDUCT_OPCODE_SUB)
REDUCT_BUILD_INTRINSIC_VARIADIC(mul, REDUCT_OPCODE_MUL)
REDUCT_BUILD_INTRINSIC_VARIADIC(div, REDUCT_OPCODE_DIV)
REDUCT_BUILD_INTRINSIC_VARIADIC(mod, REDUCT_OPCODE_MOD)
REDUCT_BUILD_INTRINSIC_VARIADIC(bit_and, REDUCT_OPCODE_BAND)
REDUCT_BUILD_INTRINSIC_VARIADIC(bit_or, REDUCT_OPCODE_BOR)
REDUCT_BUILD_INTRINSIC_VARIADIC(bit_xor, REDUCT_OPCODE_BXOR)
REDUCT_BUILD_INTRINSIC_VARIADIC(bit_shl, REDUCT_OPCODE_SHL)
REDUCT_BUILD_INTRINSIC_VARIADIC(bit_shr, REDUCT_OPCODE_SHR)

#define REDUCT_BUILD_INTRINSIC_COMPARISON(_name, _opcode) \
    static reduct_rvsdg_origin_t* reduct_build_##_name(reduct_builder_t* builder, reduct_list_t* list) \
    { \
        return reduct_build_chained_comparison(builder, list, _opcode); \
    }

REDUCT_BUILD_INTRINSIC_COMPARISON(equal, REDUCT_OPCODE_EQ)
REDUCT_BUILD_INTRINSIC_COMPARISON(not_equal, REDUCT_OPCODE_NEQ)
REDUCT_BUILD_INTRINSIC_COMPARISON(less, REDUCT_OPCODE_LT)
REDUCT_BUILD_INTRINSIC_COMPARISON(less_equal, REDUCT_OPCODE_LE)
REDUCT_BUILD_INTRINSIC_COMPARISON(greater, REDUCT_OPCODE_GT)
REDUCT_BUILD_INTRINSIC_COMPARISON(greater_equal, REDUCT_OPCODE_GE)

const reduct_native_def_t reductIntrinsics[UINT8_MAX + 1] = {
    {"quote", NULL, reduct_build_quote},
    {"do", NULL, reduct_build_do},
    {"lambda", NULL, reduct_build_lambda},
    {"->", NULL, reduct_build_thread},
    {"def", NULL, reduct_build_def},
    {"import", NULL, reduct_build_import},
    {"if", NULL, reduct_build_if},
    {"cond", NULL, reduct_build_cond},
    {"match", NULL, reduct_build_match},
    {"and", reduct_build_and_native, reduct_build_and},
    {"or", reduct_build_or_native, reduct_build_or},
    {"not", reduct_build_not_native, reduct_build_not},
    {"++", reduct_build_inc_native, reduct_build_inc},
    {"--", reduct_build_dec_native, reduct_build_dec},
    [REDUCT_OPCODE_RECUR] = {"recur", NULL, reduct_build_recur},
    [REDUCT_OPCODE_LIST] = {"list", reduct_build_list_native, reduct_build_list},
    [REDUCT_OPCODE_ADD] = {"+", reduct_build_add_native, reduct_build_add},
    [REDUCT_OPCODE_SUB] = {"-", reduct_build_sub_native, reduct_build_sub},
    [REDUCT_OPCODE_MUL] = {"*", reduct_build_mul_native, reduct_build_mul},
    [REDUCT_OPCODE_DIV] = {"/", reduct_build_div_native, reduct_build_div},
    [REDUCT_OPCODE_MOD] = {"%", reduct_build_mod_native, reduct_build_mod},
    [REDUCT_OPCODE_BAND] = {"&", reduct_build_band_native, reduct_build_bit_and},
    [REDUCT_OPCODE_BOR] = {"|", reduct_build_bor_native, reduct_build_bit_or},
    [REDUCT_OPCODE_BXOR] = {"^", reduct_build_bxor_native, reduct_build_bit_xor},
    [REDUCT_OPCODE_BNOT] = {"~", reduct_build_bnot_native, reduct_build_bit_not},
    [REDUCT_OPCODE_SHL] = {"<<", reduct_build_shl_native, reduct_build_bit_shl},
    [REDUCT_OPCODE_SHR] = {">>", reduct_build_shr_native, reduct_build_bit_shr},
    [REDUCT_OPCODE_EQ] = {"==", reduct_build_eq_native, reduct_build_equal},
    [REDUCT_OPCODE_NEQ] = {"!=", reduct_build_neq_native, reduct_build_not_equal},
    [REDUCT_OPCODE_LT] = {"<", reduct_build_lt_native, reduct_build_less},
    [REDUCT_OPCODE_LE] = {"<=", reduct_build_le_native, reduct_build_less_equal},
    [REDUCT_OPCODE_GT] = {">", reduct_build_gt_native, reduct_build_greater},
    [REDUCT_OPCODE_GE] = {">=", reduct_build_ge_native, reduct_build_greater_equal},
};

static inline reduct_rvsdg_origin_t* reduct_build_dispatch_string(reduct_builder_t* builder, reduct_handle_t handle)
{
    assert(builder != NULL);

    reduct_string_t* string = REDUCT_HANDLE_TO_STRING(handle);
    if (string->flags & REDUCT_STRING_FLAG_QUOTED)
    {
        return reduct_build_constant(builder, handle);
    }

    reduct_native_resolution_t resolution = reduct_native_resolve(builder->reduct, string);
    if (!REDUCT_HANDLE_IS_UNSET(resolution.native))
    {
        return reduct_build_constant(builder, resolution.native);
    }

    if (resolution.intrinsic != NULL)
    {
        return reduct_build_constant(builder, handle);
    }

    reduct_builder_local_t* local = reduct_builder_resolve_local(builder, builder->scope, string);
    if (local != NULL)
    {
        REDUCT_BUILD_ERROR_ASSERT(builder, local->value != NULL, "symbol '%.*s' is not yet defined",
            (int)string->length, string->chars);
        return local->value;
    }

    string = reduct_string_ensure_interned(builder->reduct, string);
    if (string == builder->eString)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_E());
    }
    if (string == builder->piString)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_PI());
    }
    if (string == builder->trueString)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_TRUE());
    }
    if (string == builder->falseString)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_FALSE());
    }
    if (string == builder->noneString)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_NONE());
    }

    REDUCT_BUILD_ERROR(builder, handle, "unknown symbol '%.*s'", (int)string->length, string->chars);
}

static inline bool reduct_builder_is_data(reduct_builder_t* builder, reduct_handle_t handle)
{
    if (REDUCT_HANDLE_IS_CONSTANT(handle))
    {
        return true;
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = REDUCT_HANDLE_TO_STRING(handle);
        return (string->flags & REDUCT_STRING_FLAG_QUOTED) != 0;
    }

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        if (list->length == 0)
        {
            return true;
        }

        reduct_handle_t head = list->handles[0];
        return reduct_builder_is_data(builder, head);
    }

    return false;
}

static inline reduct_rvsdg_origin_t* reduct_build_dispatch_list(reduct_builder_t* builder, reduct_handle_t handle)
{
    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
    assert(builder != NULL);
    assert(list != NULL);

    if (list->length == 0)
    {
        return reduct_build_constant(builder, REDUCT_HANDLE_CREATE_LIST(builder->reduct, 0));
    }

    reduct_handle_t head = list->handles[0];
    if (reduct_builder_is_data(builder, head))
    {
        return reduct_build_generic_list(builder, handle, 0, REDUCT_OPCODE_LIST);
    }

    if (REDUCT_HANDLE_IS_STRING(head))
    {
        reduct_native_resolution_t resolution = reduct_native_resolve(builder->reduct, REDUCT_HANDLE_TO_STRING(head));
        if (resolution.intrinsic != NULL)
        {
            return resolution.intrinsic(builder, list);
        }

        if (!REDUCT_HANDLE_IS_UNSET(resolution.native))
        {
            return reduct_build_call(builder, reduct_build_constant(builder, resolution.native), list, 1);
        }
    }

    reduct_rvsdg_origin_t* callable = reduct_build_handle(builder, head);
    return reduct_build_call(builder, callable, list, 1);
}

static reduct_rvsdg_origin_t* reduct_build_handle(reduct_builder_t* builder, reduct_handle_t handle)
{
    assert(builder != NULL);

    reduct_item_t* previousItem = builder->lastItem;
    if (REDUCT_HANDLE_IS_ITEM(handle))
    {
        reduct_item_t* item = REDUCT_HANDLE_TO_ITEM(handle);
        if (!reduct_site_is_none(item->site))
        {
            builder->lastItem = item;
        }
    }

    reduct_rvsdg_origin_t* out;
    if (REDUCT_HANDLE_IS_CONSTANT(handle))
    {
        out = reduct_build_constant(builder, handle);
    }
    else if (REDUCT_HANDLE_IS_STRING(handle))
    {
        out = reduct_build_dispatch_string(builder, handle);
    }
    else if (REDUCT_HANDLE_IS_LIST(handle))
    {
        out = reduct_build_dispatch_list(builder, handle);
    }
    else if (REDUCT_HANDLE_IS_NATIVE(handle))
    {
        out = reduct_build_constant(builder, handle);
    }
    else
    {
        REDUCT_BUILD_ERROR_LAST(builder, "unexpected %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
    }

    if (builder->lastItem != NULL)
    {
        reduct_item_t* originItem = REDUCT_RVSDG_ORIGIN_TO_ITEM(out);
        reduct_rvsdg_node_t* owner = reduct_rvsdg_origin_node(out);
        reduct_item_t* ownerItem = owner != NULL ? REDUCT_RVSDG_NODE_TO_ITEM(owner)
                                                 : REDUCT_RVSDG_REGION_TO_ITEM(reduct_rvsdg_origin_region(out));

        if (reduct_site_is_none(originItem->site))
        {
            originItem->site = builder->lastItem->site;
        }
        if (reduct_site_is_none(ownerItem->site))
        {
            ownerItem->site = builder->lastItem->site;
        }
    }

    builder->lastItem = previousItem;
    return out;
}
static reduct_rvsdg_origin_t* reduct_build_generic_list(reduct_builder_t* builder, reduct_handle_t list,
    uint32_t startIdx, reduct_opcode_t op)
{
    if (!REDUCT_HANDLE_IS_LIST(list))
    {
        REDUCT_BUILD_ERROR(builder, list, "expected list, got %s", REDUCT_HANDLE_GET_TYPE_STRING(list));
    }
    reduct_list_t* listPtr = REDUCT_HANDLE_TO_LIST(list);

    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new_simple_opcode(builder->reduct, builder->scope->region, op);

    for (uint32_t i = startIdx; i < listPtr->length; i++)
    {
        reduct_rvsdg_node_connect_input(builder->reduct, node, reduct_build_handle(builder, listPtr->handles[i]));
    }

    return node->output;
}

static reduct_rvsdg_origin_t* reduct_build_generic_block(reduct_builder_t* builder, reduct_handle_t list,
    uint32_t startIdx)
{
    reduct_rvsdg_origin_t* last = NULL;

    if (!REDUCT_HANDLE_IS_LIST(list))
    {
        REDUCT_BUILD_ERROR(builder, list, "expected list, got %s", REDUCT_HANDLE_GET_TYPE_STRING(list));
    }

    reduct_list_t* listPtr = REDUCT_HANDLE_TO_LIST(list);
    for (uint32_t i = startIdx; i < listPtr->length; i++)
    {
        last = reduct_build_handle(builder, listPtr->handles[i]);
    }

    if (last == NULL)
    {
        last = reduct_build_constant(builder, REDUCT_HANDLE_NONE());
    }

    return last;
}

REDUCT_API reduct_handle_t reduct_build(reduct_t* reduct, reduct_handle_t ast)
{
    if (!REDUCT_HANDLE_IS_LIST(ast))
    {
        REDUCT_ERROR_THROW(reduct, "expected list as root of AST, got %s", REDUCT_HANDLE_GET_TYPE_STRING(ast));
    }

    reduct_builder_t* builder = calloc(1, sizeof(reduct_builder_t));
    if (builder == NULL)
    {
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    reduct_rvsdg_node_t* lambda = NULL;
    reduct_error_t error = REDUCT_ERROR();
    REDUCT_ERROR_TRY(reduct, &error)
    {
        builder->reduct = reduct;
        builder->lastItem = REDUCT_HANDLE_TO_ITEM(ast);
        builder->eString = reduct_string_lookup(reduct, "e", 1, REDUCT_STRING_LOOKUP_NONE);
        builder->piString = reduct_string_lookup(reduct, "pi", 2, REDUCT_STRING_LOOKUP_NONE);
        builder->noneString = reduct_string_lookup(reduct, "none", 4, REDUCT_STRING_LOOKUP_NONE);
        builder->trueString = reduct_string_lookup(reduct, "true", 4, REDUCT_STRING_LOOKUP_NONE);
        builder->falseString = reduct_string_lookup(reduct, "false", 5, REDUCT_STRING_LOOKUP_NONE);

        lambda = reduct_rvsdg_node_new_lambda(builder->reduct, NULL);
        REDUCT_RVSDG_NODE_TO_ITEM(lambda)->site = REDUCT_HANDLE_TO_ITEM(ast)->site;

        reduct_builder_scope_t scope;
        reduct_builder_enter_scope(builder, &scope, lambda->firstRegion, lambda);

        reduct_rvsdg_origin_t* origin = reduct_build_handle(builder, ast);
        reduct_rvsdg_edge_connect(builder->reduct, origin, lambda->firstRegion->result);
    }

    free(builder->imports);
    free(builder);

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        reduct_error_raise(reduct, error.site, error.type, "%s", error.message);
    }

    return REDUCT_HANDLE_FROM_RVSDG_NODE(lambda);
}

REDUCT_API void reduct_build_register_intrinsics(struct reduct* reduct)
{
    for (uint32_t i = 0; i < UINT8_MAX + 1; i++)
    {
        if (reductIntrinsics[i].name != NULL)
        {
            reduct_native_register(reduct, (reduct_native_def_t*)&reductIntrinsics[i], 1);
        }
    }
}

REDUCT_API reduct_native_fn reduct_builder_get_opcode_native(reduct_opcode_t op)
{
    reduct_opcode_t base = REDUCT_OPCODE_BASE(op);
    if (base >= UINT8_MAX + 1)
    {
        return NULL;
    }
    return reductIntrinsics[base].nativeFn;
}
