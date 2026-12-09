#include <reduct/build.h>
#include <reduct/core.h>
#include <reduct/defs.h>
#include <reduct/dump.h>
#include <reduct/function.h>
#include <reduct/handle.h>
#include <reduct/inst.h>
#include <reduct/list.h>
#include <reduct/optimize.h>
#include <reduct/rvsdg.h>

#include <stdio.h>
#include <string.h>

REDUCT_API void reduct_optimize_global_init(reduct_optimize_global_t* global)
{
    assert(global != NULL);
    global->lastFlags = REDUCT_OPTIMIZE_NONE;
}

REDUCT_API void reduct_optimize_global_deinit(reduct_optimize_global_t* global)
{
    assert(global != NULL);
    global->lastFlags = REDUCT_OPTIMIZE_NONE;
}

static reduct_rvsdg_origin_t* reduct_optimize_localize_origin(reduct_t* reduct, reduct_rvsdg_region_t* targetRegion,
    reduct_rvsdg_origin_t* remoteOrigin)
{
    if (remoteOrigin == NULL)
    {
        return NULL;
    }

    if (reduct_rvsdg_origin_region(remoteOrigin) == targetRegion)
    {
        return remoteOrigin;
    }

    reduct_handle_t constant;
    if (reduct_rvsdg_origin_constant(remoteOrigin, &constant))
    {
        return reduct_rvsdg_node_new_simple_constant(reduct, targetRegion, constant)->output;
    }

    return reduct_rvsdg_region_lift_origin(reduct, targetRegion, remoteOrigin);
}

static bool reduct_optimize_constant_is_pure(reduct_t* reduct, reduct_handle_t constant)
{
    if (!REDUCT_HANDLE_IS_STRING(constant))
    {
        return true;
    }

    reduct_string_t* string = reduct_handle_as_string(reduct, constant);
    if (!reduct_string_is_native(reduct, string))
    {
        return true;
    }

    // Native bindings whose name ends in a bang are side effecting.
    return string->length == 0 || string->chars[string->length - 1] != '!';
}

static bool reduct_optimize_node_is_pure(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    if (reduct_rvsdg_node_is_constant(node))
    {
        return reduct_optimize_constant_is_pure(reduct, node->constant);
    }

    if (!reduct_rvsdg_node_is_opcode(node))
    {
        return true;
    }

    if (REDUCT_OPCODE_IS_CALL(node->opcode))
    {
        reduct_handle_t callable;
        if (!reduct_rvsdg_node_input_constant(node, 0, &callable))
        {
            return true;
        }
        return reduct_optimize_constant_is_pure(reduct, callable);
    }

    return true;
}

static inline void reduct_optimize_inherit_site(reduct_rvsdg_node_t* node, reduct_rvsdg_node_t* from)
{
    REDUCT_RVSDG_NODE_TO_ITEM(node)->site = REDUCT_RVSDG_NODE_TO_ITEM(from)->site;
}

static inline reduct_rvsdg_origin_t* reduct_optimize_new_constant(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_handle_t value)
{
    return reduct_rvsdg_node_new_simple_constant(reduct, region, value)->output;
}

static inline reduct_rvsdg_origin_t* reduct_optimize_new_binary(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_opcode_t opcode, reduct_rvsdg_origin_t* left, reduct_rvsdg_origin_t* right)
{
    return reduct_rvsdg_node_new_simple_binary(reduct, region, opcode, left, right)->output;
}

static bool reduct_optimize_constant_folding(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    if (!reduct_optimize_node_is_pure(reduct, node))
    {
        return false;
    }

    if (!reduct_rvsdg_node_is_opcode(node))
    {
        return false;
    }

    for (uint16_t i = 0; i < node->inputCount; i++)
    {
        if (!reduct_rvsdg_origin_constant(reduct_rvsdg_node_input_source(node, i), NULL))
        {
            return false;
        }
    }

    REDUCT_SCRATCH_GET(reduct, args, reduct_handle_t, node->inputCount);
    for (uint16_t i = 0; i < node->inputCount; i++)
    {
        reduct_rvsdg_origin_constant(reduct_rvsdg_node_input_source(node, i), &args[i]);
    }

    reduct_handle_t result = REDUCT_HANDLE_NIL(reduct);
    reduct_error_t error = REDUCT_ERROR();
    bool foldable = true;

    REDUCT_ERROR_TRY(reduct, &error)
    {
        if (REDUCT_OPCODE_IS_CALL(node->opcode) && node->inputCount > 0)
        {
            reduct_string_t* string = reduct_handle_as_string(reduct, args[0]);
            if (reduct_string_is_native(reduct, string))
            {
                result = string->native(reduct, node->inputCount - 1, &args[1]);
            }
            else
            {
                foldable = false;
            }
        }
        else
        {
            reduct_native_fn nativeFn = reduct_builder_get_opcode_native(node->opcode);
            if (nativeFn != NULL)
            {
                result = nativeFn(reduct, node->inputCount, args);
            }
            else
            {
                foldable = false;
            }
        }
    }

    // The arguments buffer is allocated before the error handler is pushed, so the handler restores the scratch state
    // to one that still holds it; releasing it therefore remains the job of this function.
    REDUCT_SCRATCH_PUT(reduct, args);

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        // Folding is an optimization, so it must not change which errors the program raises or when it raises them.
        // Raising here would fail the program while it is being compiled, outside the extent of any `try` that
        // surrounds the call, which would make the error impossible to catch. Leaving the node alone defers the same
        // error to the point where the evaluator makes the call.
        return false;
    }

    if (!foldable)
    {
        return false;
    }

    reduct_rvsdg_node_t* resultNode = reduct_rvsdg_node_new_simple_constant(reduct, node->region, result);
    reduct_optimize_inherit_site(resultNode, node);
    reduct_rvsdg_origin_redirect_users(node->output, resultNode->output);

    return true;
}

static void reduct_optimize_clone_node_structure(reduct_t* reduct, reduct_rvsdg_node_t* oldNode,
    reduct_rvsdg_region_t* newParentRegion)
{
    reduct_rvsdg_node_t* newNode = reduct_rvsdg_node_new(reduct);
    newNode->type = oldNode->type;
    newNode->flags = oldNode->flags;
    reduct_optimize_inherit_site(newNode, oldNode);

    if (newParentRegion != NULL)
    {
        reduct_rvsdg_region_add_node(newParentRegion, newNode);
    }

    if (reduct_rvsdg_node_is_opcode(oldNode))
    {
        newNode->opcode = oldNode->opcode;
    }
    else if (reduct_rvsdg_node_is_constant(oldNode))
    {
        newNode->constant = oldNode->constant;
    }

    oldNode->output->scratch = newNode->output;

    for (uint16_t i = 0; i < oldNode->inputCount; i++)
    {
        reduct_rvsdg_node_add_input(reduct, newNode);
    }

    for (reduct_rvsdg_region_t* oldSub = oldNode->firstRegion; oldSub != NULL; oldSub = oldSub->next)
    {
        reduct_rvsdg_region_t* newSub = reduct_rvsdg_node_add_region(reduct, newNode);

        for (reduct_rvsdg_origin_t* oldArg = oldSub->firstArgument; oldArg != NULL; oldArg = oldArg->next)
        {
            reduct_rvsdg_origin_t* newArg = reduct_rvsdg_region_add_argument(reduct, newSub);
            oldArg->scratch = newArg;
        }

        for (reduct_rvsdg_node_t* oldSubNode = oldSub->firstNode; oldSubNode != NULL; oldSubNode = oldSubNode->next)
        {
            reduct_optimize_clone_node_structure(reduct, oldSubNode, newSub);
        }
    }
}

static void reduct_optimize_clone_node_connect_edges(reduct_t* reduct, reduct_rvsdg_node_t* oldNode)
{
    reduct_rvsdg_origin_t* newOut = oldNode->output->scratch;
    assert(newOut != NULL);

    reduct_rvsdg_node_t* newNode = reduct_rvsdg_origin_node(newOut);
    assert(newNode != NULL);

    for (uint16_t i = 0; i < oldNode->inputCount; i++)
    {
        reduct_rvsdg_origin_t* oldOrigin = reduct_rvsdg_node_input_origin(oldNode, i);
        if (oldOrigin == NULL)
        {
            continue;
        }

        reduct_rvsdg_origin_t* newOrigin = oldOrigin->scratch;

        reduct_rvsdg_user_t* newUser = reduct_rvsdg_node_input(newNode, i);
        assert(newUser != NULL);

        reduct_rvsdg_edge_connect(reduct, newOrigin != NULL ? newOrigin : oldOrigin, newUser);
    }

    reduct_rvsdg_region_t* oldSub = oldNode->firstRegion;
    reduct_rvsdg_region_t* newSub = newNode->firstRegion;
    while (oldSub != NULL)
    {
        reduct_rvsdg_origin_t* oldRes = reduct_rvsdg_user_origin(oldSub->result);
        if (oldRes != NULL)
        {
            reduct_rvsdg_origin_t* newRes = oldRes->scratch;
            reduct_rvsdg_edge_connect(reduct, newRes != NULL ? newRes : oldRes, newSub->result);
        }

        for (reduct_rvsdg_node_t* oldSubNode = oldSub->firstNode; oldSubNode != NULL; oldSubNode = oldSubNode->next)
        {
            reduct_optimize_clone_node_connect_edges(reduct, oldSubNode);
        }

        oldSub = oldSub->next;
        newSub = newSub->next;
    }
}

static bool reduct_optimize_function_inlining(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    if (!reduct_rvsdg_node_is_opcode(node) || !REDUCT_OPCODE_IS_CALL(node->opcode))
    {
        return false;
    }

    reduct_rvsdg_node_t* callable = reduct_rvsdg_node_input_source_node(node, 0);
    if (callable == NULL || !reduct_rvsdg_node_is_lambda(callable))
    {
        return false;
    }

    reduct_rvsdg_region_t* body = callable->firstRegion;
    if (body == NULL)
    {
        return false;
    }

    uint16_t paramCount = reduct_rvsdg_node_lambda_arity(callable);
    uint16_t argCount = (uint16_t)(node->inputCount - 1); // The first input holds the callable.
    bool isVariadic = (callable->flags & REDUCT_RVSDG_NODE_FLAGS_LAMBDA_VARIADIC) != 0;

    if (isVariadic)
    {
        REDUCT_ERROR_ASSERT(reduct, argCount >= paramCount - 1, "not enough arguments for variadic lambda");
    }
    else if (argCount != paramCount)
    {
        return false;
    }

    reduct_rvsdg_region_t* callerRegion = node->region;
    REDUCT_SCRATCH_GET(reduct, replacements, reduct_rvsdg_origin_t*, body->argumentCount);

    for (reduct_rvsdg_origin_t* arg = body->firstArgument; arg != NULL; arg = arg->next)
    {
        uint16_t captureIndex;
        uint16_t parameterIndex;
        reduct_rvsdg_origin_t* replacement = NULL;

        if (reduct_rvsdg_region_capture_index(body, arg->index, &captureIndex))
        {
            replacement = reduct_optimize_localize_origin(reduct, callerRegion,
                reduct_rvsdg_node_input_source(callable, captureIndex));
        }
        else if (reduct_rvsdg_region_parameter_index(body, arg->index, &parameterIndex))
        {
            if (isVariadic && parameterIndex == paramCount - 1)
            {
                // The rest parameter receives a list of the remaining arguments.
                reduct_rvsdg_node_t* listNode =
                    reduct_rvsdg_node_new_simple_opcode(reduct, callerRegion, REDUCT_OPCODE_LIST);
                for (uint16_t i = paramCount; i < node->inputCount; i++)
                {
                    reduct_rvsdg_node_connect_input(reduct, listNode, reduct_rvsdg_node_input_origin(node, i));
                }
                replacement = listNode->output;
            }
            else
            {
                replacement = reduct_rvsdg_node_input_origin(node, (uint16_t)(parameterIndex + 1));
            }
        }

        replacements[arg->index] = replacement;
    }

    for (reduct_rvsdg_origin_t* arg = body->firstArgument; arg != NULL; arg = arg->next)
    {
        arg->scratch = replacements[arg->index];
    }

    for (reduct_rvsdg_node_t* bodyNode = body->firstNode; bodyNode != NULL; bodyNode = bodyNode->next)
    {
        reduct_optimize_clone_node_structure(reduct, bodyNode, callerRegion);
    }

    for (reduct_rvsdg_node_t* bodyNode = body->firstNode; bodyNode != NULL; bodyNode = bodyNode->next)
    {
        reduct_optimize_clone_node_connect_edges(reduct, bodyNode);
    }

    reduct_rvsdg_origin_t* result = reduct_rvsdg_user_origin(body->result);
    if (result != NULL)
    {
        reduct_rvsdg_origin_redirect_users(node->output, result->scratch != NULL ? result->scratch : result);
    }

    reduct_rvsdg_region_clear_scratch(body);
    reduct_rvsdg_node_delete(reduct, node);

    REDUCT_SCRATCH_PUT(reduct, replacements);

    return true;
}

static reduct_handle_t reduct_optimize_alist_partial_from_node(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    // The result of this function will be an alist however it might store rvsdg nodes as values. So we cant use it as
    // the final output but its fine for functions which we know only acts on the keys.

    assert(reduct != NULL);
    assert(node != NULL);

    if (reduct_rvsdg_node_is_constant(node))
    {
        return node->constant;
    }

    assert(reduct_rvsdg_node_has_opcode(node, REDUCT_OPCODE_LIST));

    reduct_list_t* list = reduct_list_new(reduct, node->inputCount);

    size_t i = 0;
    for (reduct_rvsdg_user_t* current = node->firstInput; current != NULL; current = current->next)
    {
        reduct_rvsdg_node_t* pairNode = reduct_rvsdg_origin_node(reduct_rvsdg_user_origin(current));
        if (pairNode == NULL)
        {
            continue;
        }

        if (reduct_rvsdg_node_is_constant(pairNode))
        {
            list->handles[i++] = pairNode->constant;
            continue;
        }

        if (!reduct_rvsdg_node_has_opcode(pairNode, REDUCT_OPCODE_LIST) || pairNode->inputCount < 2)
        {
            list->handles[i++] = REDUCT_HANDLE_FROM_RVSDG_ORIGIN(pairNode->output);
            continue;
        }

        reduct_rvsdg_node_t* keyNode = reduct_rvsdg_node_input_node(pairNode, 0);
        assert(keyNode != NULL && reduct_rvsdg_node_is_constant(keyNode));

        reduct_list_t* pair = reduct_list_new(reduct, pairNode->inputCount);
        pair->handles[0] = keyNode->constant;
        for (uint16_t v = 1; v < pairNode->inputCount; v++)
        {
            pair->handles[v] = REDUCT_HANDLE_FROM_RVSDG_ORIGIN(reduct_rvsdg_node_input_origin(pairNode, v));
        }
        list->handles[i++] = REDUCT_HANDLE_FROM_LIST(pair);
    }

    list->length = (uint32_t)i;

    return REDUCT_HANDLE_FROM_LIST(list);
}

static reduct_rvsdg_origin_t* reduct_optimize_handle_to_origin(reduct_t* reduct, reduct_handle_t handle,
    reduct_rvsdg_region_t* parent)
{
    assert(reduct != NULL);
    assert(parent != NULL);

    if (REDUCT_HANDLE_IS_RVSDG_ORIGIN(handle))
    {
        return REDUCT_HANDLE_TO_RVSDG_ORIGIN(handle);
    }

    if (!REDUCT_HANDLE_IS_LIST(handle))
    {
        return reduct_optimize_new_constant(reduct, parent, handle);
    }

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
    reduct_rvsdg_node_t* result = reduct_rvsdg_node_new_simple_opcode(reduct, parent, REDUCT_OPCODE_LIST);
    for (uint32_t i = 0; i < list->length; i++)
    {
        reduct_rvsdg_origin_t* element = reduct_optimize_handle_to_origin(reduct, list->handles[i], parent);
        assert(element != NULL);

        reduct_rvsdg_node_connect_input(reduct, result, element);
    }
    return result->output;
}

static bool reduct_optimize_alist_resolve_path(reduct_t* reduct, reduct_handle_t alist, reduct_handle_t path,
    size_t depth, bool* outMiss, reduct_handle_t* outValue)
{
    assert(reduct != NULL);
    assert(outMiss != NULL);
    assert(outValue != NULL);

    reduct_list_t* pathList = REDUCT_HANDLE_IS_LIST(path) ? REDUCT_HANDLE_TO_LIST(path) : NULL;
    size_t keyCount = (pathList != NULL) ? pathList->length : 1;
    if (depth > keyCount)
    {
        depth = keyCount;
    }

    reduct_handle_t current = alist;
    for (size_t i = 0; i < depth; i++)
    {
        reduct_handle_t key = (pathList != NULL) ? pathList->handles[i] : path;
        if (!REDUCT_HANDLE_IS_STRING(key))
        {
            return false;
        }

        // Every intermediate alist must be a real runtime list to descend into.
        if (!REDUCT_HANDLE_IS_LIST(current) || REDUCT_HANDLE_IS_RVSDG_ORIGIN(current))
        {
            return false;
        }

        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(current);
        reduct_string_t* internedKey = reduct_string_ensure_interned(reduct, REDUCT_HANDLE_TO_STRING(key));

        reduct_list_t* pair = NULL;
        for (uint32_t j = 0; j < list->length; j++)
        {
            reduct_handle_t entry = list->handles[j];
            if (!REDUCT_HANDLE_IS_LIST(entry) || REDUCT_HANDLE_IS_RVSDG_ORIGIN(entry))
            {
                continue;
            }

            reduct_list_t* entryList = REDUCT_HANDLE_TO_LIST(entry);
            if (entryList->length < 2 || !REDUCT_HANDLE_IS_STRING(entryList->handles[0]))
            {
                continue;
            }

            if (reduct_string_ensure_interned(reduct, REDUCT_HANDLE_TO_STRING(entryList->handles[0])) == internedKey)
            {
                pair = entryList;
                break;
            }
        }

        if (pair == NULL)
        {
            *outMiss = true;
            *outValue = REDUCT_HANDLE_NIL(reduct);
            return true;
        }

        current = pair->handles[1];
    }

    *outMiss = false;
    *outValue = current;
    return true;
}

static bool reduct_optimize_alist_is_keys_constant(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    if (reduct_rvsdg_node_is_constant(node))
    {
        return true;
    }

    if (!reduct_rvsdg_node_is_opcode(node) || node->opcode != REDUCT_OPCODE_LIST)
    {
        return false;
    }

    for (reduct_rvsdg_user_t* input = node->firstInput; input != NULL; input = input->next)
    {
        reduct_rvsdg_node_t* pair = reduct_rvsdg_origin_node(reduct_rvsdg_user_origin(input));
        if (pair == NULL)
        {
            return false;
        }

        if (reduct_rvsdg_node_has_opcode(pair, REDUCT_OPCODE_LIST))
        {
            reduct_rvsdg_node_t* key = reduct_rvsdg_node_input_node(pair, 0);
            if (key == NULL || !reduct_rvsdg_node_is_constant(key))
            {
                return false;
            }
        }
        else if (!reduct_rvsdg_node_is_constant(pair))
        {
            return false;
        }
    }

    return true;
}

static bool reduct_optimize_is_const(reduct_t* reduct, reduct_rvsdg_origin_t* origin, double value)
{
    reduct_handle_t constant;
    if (!reduct_rvsdg_origin_constant(origin, &constant) || !REDUCT_HANDLE_IS_NUMBER(constant))
    {
        return false;
    }

    return REDUCT_HANDLE_TO_NUMBER(constant) == value;
}

reduct_handle_t reduct_stdlib_merge(reduct_t* reduct, size_t argc, reduct_handle_t* argv);
reduct_handle_t reduct_stdlib_get_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv);
reduct_handle_t reduct_stdlib_assoc_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv);
reduct_handle_t reduct_stdlib_dissoc_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv);
reduct_handle_t reduct_stdlib_update_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv);
reduct_handle_t reduct_stdlib_keys(reduct_t* reduct, size_t argc, reduct_handle_t* argv);
reduct_handle_t reduct_stdlib_nth(reduct_t* reduct, size_t argc, reduct_handle_t* argv);

static reduct_rvsdg_origin_t* reduct_optimize_algebraic_simplification_call_inner(reduct_t* reduct,
    reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    reduct_rvsdg_node_t* callable = reduct_rvsdg_node_input_node(node, 0);
    if (callable == NULL || !reduct_rvsdg_node_is_constant(callable))
    {
        return NULL;
    }

    if (!REDUCT_HANDLE_IS_STRING(callable->constant))
    {
        return NULL;
    }

    // Handles alist manipulation where only the keys are known at compile-time but not the values.
    reduct_string_t* string = reduct_handle_as_string(reduct, callable->constant);
    if (string->native == reduct_stdlib_merge)
    {
        reduct_rvsdg_user_t* input = reduct_rvsdg_node_input(node, 1);
        if (input == NULL)
        {
            return reduct_optimize_new_constant(reduct, node->region, REDUCT_HANDLE_NIL(reduct));
        }

        for (reduct_rvsdg_user_t* current = input; current != NULL; current = current->next)
        {
            reduct_rvsdg_node_t* alist = reduct_rvsdg_origin_node(reduct_rvsdg_user_origin(current));
            if (alist == NULL || !reduct_optimize_alist_is_keys_constant(reduct, alist))
            {
                return NULL;
            }
        }

        uint64_t i = 0;
        REDUCT_SCRATCH_GET(reduct, args, reduct_handle_t, node->inputCount - 1);
        for (reduct_rvsdg_user_t* current = input; current != NULL; current = current->next)
        {
            args[i] = reduct_optimize_alist_partial_from_node(reduct,
                reduct_rvsdg_origin_node(reduct_rvsdg_user_origin(current)));
            i++;
        }

        reduct_handle_t result = reduct_stdlib_merge(reduct, node->inputCount - 1, &args[0]);
        REDUCT_SCRATCH_PUT(reduct, args);

        return reduct_optimize_handle_to_origin(reduct, result, node->region);
    }
    if (string->native == reduct_stdlib_get_in)
    {
        reduct_rvsdg_node_t* alistNode = reduct_rvsdg_node_input_node(node, 1);
        reduct_rvsdg_node_t* pathNode = reduct_rvsdg_node_input_node(node, 2);

        if (alistNode == NULL || pathNode == NULL || !reduct_rvsdg_node_is_constant(pathNode) ||
            !reduct_optimize_alist_is_keys_constant(reduct, alistNode))
        {
            return NULL;
        }

        reduct_handle_t alist = reduct_optimize_alist_partial_from_node(reduct, alistNode);

        reduct_handle_t defaultVal = REDUCT_HANDLE_NIL(reduct);
        if (node->inputCount == 4)
        {
            reduct_rvsdg_node_t* defaultNode = reduct_rvsdg_node_input_node(node, 3);
            if (defaultNode == NULL || !reduct_rvsdg_node_is_constant(defaultNode))
            {
                return NULL;
            }
            defaultVal = defaultNode->constant;
        }

        bool miss = false;
        reduct_handle_t value = REDUCT_HANDLE_NIL(reduct);
        if (!reduct_optimize_alist_resolve_path(reduct, alist, pathNode->constant, SIZE_MAX, &miss, &value))
        {
            return NULL;
        }

        reduct_handle_t result = miss ? defaultVal : value;
        return reduct_optimize_handle_to_origin(reduct, result, node->region);
    }
    if (string->native == reduct_stdlib_assoc_in)
    {
        reduct_rvsdg_node_t* alistNode = reduct_rvsdg_node_input_node(node, 1);
        reduct_rvsdg_node_t* pathNode = reduct_rvsdg_node_input_node(node, 2);
        reduct_rvsdg_node_t* valueNode = reduct_rvsdg_node_input_node(node, 3);

        if (alistNode == NULL || pathNode == NULL || valueNode == NULL ||
            pathNode->type != REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST ||
            !reduct_optimize_alist_is_keys_constant(reduct, alistNode))
        {
            return NULL;
        }

        if (valueNode->type != REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST)
        {
            return NULL;
        }

        reduct_handle_t alist = reduct_optimize_alist_partial_from_node(reduct, alistNode);

        reduct_list_t* pathList =
            REDUCT_HANDLE_IS_LIST(pathNode->constant) ? REDUCT_HANDLE_TO_LIST(pathNode->constant) : NULL;
        size_t parentDepth = (pathList != NULL) ? pathList->length - 1 : 0;
        bool miss = false;
        reduct_handle_t parent = REDUCT_HANDLE_NIL(reduct);
        if (!reduct_optimize_alist_resolve_path(reduct, alist, pathNode->constant, parentDepth, &miss, &parent) ||
            (!miss && (!REDUCT_HANDLE_IS_LIST(parent) || REDUCT_HANDLE_IS_RVSDG_ORIGIN(parent))))
        {
            return NULL;
        }

        reduct_handle_t result = reduct_assoc_in(reduct, alist, pathNode->constant, valueNode->constant);
        return reduct_optimize_handle_to_origin(reduct, result, node->region);
    }
    if (string->native == reduct_stdlib_dissoc_in)
    {
        reduct_rvsdg_node_t* alistNode = reduct_rvsdg_node_input_node(node, 1);
        reduct_rvsdg_node_t* pathNode = reduct_rvsdg_node_input_node(node, 2);

        if (alistNode == NULL || pathNode == NULL || pathNode->type != REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST ||
            !reduct_optimize_alist_is_keys_constant(reduct, alistNode))
        {
            return NULL;
        }

        reduct_handle_t alist = reduct_optimize_alist_partial_from_node(reduct, alistNode);

        reduct_list_t* pathList =
            REDUCT_HANDLE_IS_LIST(pathNode->constant) ? REDUCT_HANDLE_TO_LIST(pathNode->constant) : NULL;
        if (pathList != NULL && pathList->length == 0)
        {
            return NULL;
        }

        size_t parentDepth = (pathList != NULL) ? pathList->length - 1 : 0;
        bool miss = false;
        reduct_handle_t parent = REDUCT_HANDLE_NIL(reduct);
        if (!reduct_optimize_alist_resolve_path(reduct, alist, pathNode->constant, parentDepth, &miss, &parent) ||
            (!miss && (!REDUCT_HANDLE_IS_LIST(parent) || REDUCT_HANDLE_IS_RVSDG_ORIGIN(parent))))
        {
            return NULL;
        }

        reduct_handle_t result = reduct_dissoc_in(reduct, alist, pathNode->constant);
        return reduct_optimize_handle_to_origin(reduct, result, node->region);
    }
    if (string->native == reduct_stdlib_update_in)
    {
        reduct_rvsdg_node_t* alistNode = reduct_rvsdg_node_input_node(node, 1);
        reduct_rvsdg_node_t* pathNode = reduct_rvsdg_node_input_node(node, 2);
        reduct_rvsdg_node_t* callableNode = reduct_rvsdg_node_input_node(node, 3);

        if (alistNode == NULL || pathNode == NULL || callableNode == NULL ||
            pathNode->type != REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST ||
            !reduct_optimize_alist_is_keys_constant(reduct, alistNode) ||
            callableNode->type != REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST ||
            !REDUCT_HANDLE_IS_CALLABLE(reduct, callableNode->constant))
        {
            return NULL;
        }

        reduct_handle_t alist = reduct_optimize_alist_partial_from_node(reduct, alistNode);

        bool miss = false;
        reduct_handle_t current = REDUCT_HANDLE_NIL(reduct);
        if (!reduct_optimize_alist_resolve_path(reduct, alist, pathNode->constant, SIZE_MAX, &miss, &current) ||
            (!miss && REDUCT_HANDLE_IS_RVSDG_ORIGIN(current)))
        {
            return NULL;
        }

        reduct_handle_t result = reduct_update_in(reduct, alist, pathNode->constant, callableNode->constant);
        return reduct_optimize_handle_to_origin(reduct, result, node->region);
    }
    if (string->native == reduct_stdlib_keys)
    {
        reduct_rvsdg_node_t* alistNode = reduct_rvsdg_node_input_node(node, 1);

        if (alistNode == NULL || !reduct_optimize_alist_is_keys_constant(reduct, alistNode))
        {
            return NULL;
        }

        reduct_handle_t alist = reduct_optimize_alist_partial_from_node(reduct, alistNode);
        reduct_handle_t result = reduct_keys(reduct, alist);
        return reduct_optimize_handle_to_origin(reduct, result, node->region);
    }

    // Handles other cases where enough, but not all, information is available at compile time.
    if (string->native == reduct_stdlib_nth)
    {
        reduct_rvsdg_node_t* handleNode = reduct_rvsdg_node_input_node(node, 1);
        reduct_rvsdg_node_t* indexNode = reduct_rvsdg_node_input_node(node, 2);
        reduct_rvsdg_node_t* defaultNode = reduct_rvsdg_node_input_node(node, 3);

        if (handleNode == NULL || indexNode == NULL)
        {
            return NULL;
        }

        if (!reduct_rvsdg_node_has_opcode(handleNode, REDUCT_OPCODE_LIST))
        {
            return NULL;
        }

        if (indexNode->type != REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST || !REDUCT_HANDLE_IS_NUMBER(indexNode->constant))
        {
            return NULL;
        }

        int64_t indexVal = (int64_t)REDUCT_HANDLE_TO_NUMBER(indexNode->constant);
        if (indexVal < 0)
        {
            indexVal = handleNode->inputCount + indexVal;
            if (indexVal < 0)
            {
                return NULL;
            }
        }

        if (indexVal < 0 || indexVal >= handleNode->inputCount)
        {
            return NULL;
        }

        reduct_rvsdg_node_t* elemNode = reduct_rvsdg_node_input_node(handleNode, indexVal);
        if (elemNode == NULL)
        {
            return NULL;
        }
        return elemNode->output;
    }

    return NULL;
}

/**
 * @brief Specialize a call whose callable and arguments are known, or partly known, at compile time.
 *
 * The specializations evaluate the call with the real native, so they can raise the same errors the evaluator would. A
 * raise must not escape from here: it would fail the program while it is being compiled, which is outside the extent of
 * any `try` that surrounds the call. A failure therefore declines the specialization and leaves the call for the
 * evaluator to run, and to raise, where it belongs.
 */
static reduct_rvsdg_origin_t* reduct_optimize_algebraic_simplification_call(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    reduct_rvsdg_origin_t* result = NULL;
    reduct_error_t error = REDUCT_ERROR();

    REDUCT_ERROR_TRY(reduct, &error)
    {
        result = reduct_optimize_algebraic_simplification_call_inner(reduct, node);
    }

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        return NULL;
    }

    return result;
}

static bool reduct_optimize_algebraic_simplification(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    if (!reduct_rvsdg_node_is_opcode(node))
    {
        return false;
    }

    reduct_rvsdg_origin_t* left = reduct_rvsdg_node_input_origin(node, 0);
    reduct_rvsdg_origin_t* right = (node->inputCount > 1) ? reduct_rvsdg_node_input_origin(node, 1) : NULL;

    reduct_rvsdg_origin_t* replacement = NULL;

    switch (REDUCT_OPCODE_BASE(node->opcode))
    {
    case REDUCT_OPCODE_CALL:
    {
        replacement = reduct_optimize_algebraic_simplification_call(reduct, node);
    }
    break;
    case REDUCT_OPCODE_MOV: // Should never happen
    {
        replacement = left;
    }
    break;
    case REDUCT_OPCODE_ADD:
    {
        if (reduct_optimize_is_const(reduct, left, 0.0))
        {
            replacement = right;
        }
        else if (reduct_optimize_is_const(reduct, right, 0.0))
        {
            replacement = left;
        }
    }
    break;
    case REDUCT_OPCODE_SUB:
    {
        if (reduct_optimize_is_const(reduct, right, 0.0))
        {
            replacement = left;
        }
    }
    break;
    case REDUCT_OPCODE_MUL:
    {
        if (reduct_optimize_is_const(reduct, left, 1.0))
        {
            replacement = right;
        }
        else if (reduct_optimize_is_const(reduct, right, 1.0))
        {
            replacement = left;
        }
        else if (reduct_optimize_is_const(reduct, right, 2.0))
        {
            replacement = reduct_optimize_new_binary(reduct, node->region, REDUCT_OPCODE_ADD, left, left);
        }
        else if (reduct_optimize_is_const(reduct, left, 2.0))
        {
            replacement = reduct_optimize_new_binary(reduct, node->region, REDUCT_OPCODE_ADD, right, right);
        }
    }
    break;
    case REDUCT_OPCODE_DIV:
    {
        if (reduct_optimize_is_const(reduct, right, 1.0))
        {
            replacement = left;
        }
    }
    break;
    case REDUCT_OPCODE_BOR:
    {
        if (reduct_optimize_is_const(reduct, left, 0.0))
        {
            replacement = right;
        }
        else if (reduct_optimize_is_const(reduct, right, 0.0))
        {
            replacement = left;
        }
        else if (left != NULL && left == right)
        {
            replacement = left;
        }
    }
    break;
    case REDUCT_OPCODE_BAND:
    {
        if (reduct_optimize_is_const(reduct, left, 0.0) || reduct_optimize_is_const(reduct, right, 0.0))
        {
            replacement = reduct_optimize_new_constant(reduct, node->region, REDUCT_HANDLE_FROM_NUMBER(0.0));
        }
        else if (left != NULL && left == right)
        {
            replacement = left;
        }
    }
    break;
    case REDUCT_OPCODE_BXOR:
    {
        if (reduct_optimize_is_const(reduct, left, 0.0))
        {
            replacement = right;
        }
        else if (reduct_optimize_is_const(reduct, right, 0.0))
        {
            replacement = left;
        }
        else if (left != NULL && left == right)
        {
            replacement = reduct_optimize_new_constant(reduct, node->region, REDUCT_HANDLE_FROM_NUMBER(0.0));
        }
    }
    break;
    case REDUCT_OPCODE_SHL:
    case REDUCT_OPCODE_SHR:
    {
        if (reduct_optimize_is_const(reduct, right, 0.0))
        {
            replacement = left;
        }
    }
    break;
    case REDUCT_OPCODE_LT:
    case REDUCT_OPCODE_GT:
    {
        if (left != NULL && left == right)
        {
            replacement = reduct_optimize_new_constant(reduct, node->region, REDUCT_HANDLE_FALSE(reduct));
        }
    }
    break;
    default:
        break;
    }

    if (replacement != NULL)
    {
        reduct_rvsdg_origin_redirect_users(node->output, replacement);
        reduct_rvsdg_node_delete(reduct, node);
        return true;
    }

    return false;
}

static bool reduct_optimize_common_node_elimination(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    if (node->region == NULL)
    {
        return false;
    }

    if (!reduct_rvsdg_node_is_simple(node))
    {
        return false;
    }

    if (node->inputCount > 0)
    {
        reduct_rvsdg_origin_t* origin = reduct_rvsdg_node_input_origin(node, 0);
        if (origin != NULL)
        {
            reduct_rvsdg_edge_t* edge = origin->firstEdge;
            while (edge != NULL)
            {
                reduct_rvsdg_node_t* search = reduct_rvsdg_user_node(edge->user);
                if (search != NULL && search != node && search->region == node->region &&
                    reduct_rvsdg_node_is_identical(reduct, search, node))
                {
                    reduct_rvsdg_origin_redirect_users(node->output, search->output);
                    reduct_rvsdg_node_delete(reduct, node);
                    return true;
                }
                edge = edge->next;
            }
            return false;
        }
    }

    reduct_rvsdg_node_t* search = node->region->firstNode;
    while (search != NULL && search != node)
    {
        if (reduct_rvsdg_node_is_identical(reduct, search, node))
        {
            reduct_rvsdg_origin_redirect_users(node->output, search->output);
            reduct_rvsdg_node_delete(reduct, node);
            return true;
        }
        search = search->next;
    }

    return false;
}

static bool reduct_optimize_gamma_folding(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    if (!reduct_rvsdg_node_is_gamma(node))
    {
        return false;
    }

    reduct_handle_t predicate;
    if (!reduct_rvsdg_node_input_constant(node, 0, &predicate))
    {
        return false;
    }

    reduct_rvsdg_region_t* taken = reduct_rvsdg_node_gamma_region(node, REDUCT_HANDLE_IS_TRUTHY(predicate));
    assert(taken != NULL);

    for (reduct_rvsdg_node_t* child = taken->firstNode; child != NULL;)
    {
        reduct_rvsdg_node_t* next = child->next;
        reduct_rvsdg_region_remove_node(child);
        reduct_rvsdg_region_add_node(node->region, child);
        child = next;
    }

    for (reduct_rvsdg_origin_t* arg = taken->firstArgument; arg != NULL; arg = arg->next)
    {
        uint16_t inputIndex;
        if (!reduct_rvsdg_region_argument_to_input(taken, arg->index, &inputIndex))
        {
            continue;
        }

        reduct_rvsdg_origin_t* inputOrigin = reduct_rvsdg_node_input_origin(node, inputIndex);
        if (inputOrigin != NULL)
        {
            reduct_rvsdg_origin_redirect_users(arg, inputOrigin);
        }
    }

    reduct_rvsdg_origin_t* result = reduct_rvsdg_user_origin(taken->result);
    if (result != NULL)
    {
        reduct_rvsdg_origin_redirect_users(node->output, result);
    }

    reduct_rvsdg_node_delete(reduct, node);
    return true;
}

/**
 * @brief Check whether an input of a node is passed to a region but used by none of them.
 */
static bool reduct_optimize_input_is_dead(reduct_rvsdg_node_t* node, uint16_t inputIndex)
{
    bool mapped = false;

    for (reduct_rvsdg_region_t* region = node->firstRegion; region != NULL; region = region->next)
    {
        uint16_t argIndex;
        if (!reduct_rvsdg_node_input_to_argument(node, region, inputIndex, &argIndex))
        {
            continue;
        }

        mapped = true;

        reduct_rvsdg_origin_t* arg = reduct_rvsdg_region_argument(region, argIndex);
        if (arg != NULL && arg->edgeCount > 0)
        {
            return false;
        }
    }

    return mapped;
}

static void reduct_optimize_remove_input_arguments(reduct_rvsdg_node_t* node, uint16_t inputIndex)
{
    for (reduct_rvsdg_region_t* region = node->firstRegion; region != NULL; region = region->next)
    {
        uint16_t argIndex;
        if (!reduct_rvsdg_node_input_to_argument(node, region, inputIndex, &argIndex))
        {
            continue;
        }

        reduct_rvsdg_origin_t* arg = reduct_rvsdg_region_argument(region, argIndex);
        if (arg != NULL)
        {
            reduct_rvsdg_region_remove_argument(arg);
        }
    }
}

static bool reduct_optimize_dead_port_elimination(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    bool changed = false;

    for (int32_t i = (int32_t)node->inputCount - 1; i >= 0; i--)
    {
        if (!reduct_optimize_input_is_dead(node, (uint16_t)i))
        {
            continue;
        }

        reduct_optimize_remove_input_arguments(node, (uint16_t)i);

        reduct_rvsdg_user_t* input = reduct_rvsdg_node_input(node, (uint16_t)i);
        if (input != NULL)
        {
            reduct_rvsdg_node_remove_input(input);
        }

        changed = true;
    }

    return changed;
}

static bool reduct_optimize_invariant_inputs_mapped(reduct_rvsdg_node_t* node)
{
    for (uint16_t i = 0; i < node->inputCount; i++)
    {
        reduct_rvsdg_origin_t* origin = reduct_rvsdg_node_input_origin(node, i);
        if (origin == NULL || origin->scratch == NULL)
        {
            return false;
        }
    }
    return true;
}

typedef struct
{
    reduct_rvsdg_region_t* body;
    reduct_rvsdg_region_t* outer;
    bool changed;
} reduct_optimize_icm_push_t;

static void reduct_optimize_icm_push_node(reduct_t* reduct, reduct_rvsdg_node_t* node, reduct_optimize_icm_push_t* push)
{
    if (!reduct_optimize_node_is_pure(reduct, node) || !reduct_optimize_invariant_inputs_mapped(node))
    {
        node->output->scratch = NULL;
        return;
    }

    reduct_optimize_clone_node_structure(reduct, node, push->outer);
    reduct_optimize_clone_node_connect_edges(reduct, node);

    reduct_rvsdg_origin_t* cloneOutput = node->output->scratch;
    assert(cloneOutput != NULL);

    reduct_rvsdg_origin_t* capture = reduct_rvsdg_region_lift_origin(reduct, push->body, cloneOutput);
    capture->scratch = cloneOutput;

    reduct_rvsdg_origin_redirect_users(node->output, capture);
    reduct_rvsdg_node_delete(reduct, node);

    push->changed = true;
}

static bool reduct_optimize_invariant_code_motion_push(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    if (node->regionCount == 0 || node->region == NULL)
    {
        return false;
    }

    reduct_optimize_icm_push_t push = {.body = NULL, .outer = node->region, .changed = false};

    for (reduct_rvsdg_region_t* body = node->firstRegion; body != NULL; body = body->next)
    {
        push.body = body;

        for (reduct_rvsdg_origin_t* arg = body->firstArgument; arg != NULL; arg = arg->next)
        {
            uint16_t inputIndex;
            if (!reduct_rvsdg_region_argument_to_input(body, arg->index, &inputIndex))
            {
                arg->scratch = NULL;
                continue;
            }

            arg->scratch = reduct_rvsdg_node_input_origin(node, inputIndex);
        }

        for (reduct_rvsdg_node_t* current = body->firstNode; current != NULL;)
        {
            reduct_rvsdg_node_t* next = current->next;
            reduct_optimize_icm_push_node(reduct, current, &push);
            current = next;
        }
        reduct_rvsdg_region_clear_scratch(body);
    }

    return push.changed;
}

static bool reduct_optimize_invariant_code_motion_pull(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    if (node->regionCount == 0 || node->region == NULL)
    {
        return false;
    }

    bool changed = false;
    reduct_rvsdg_user_t* inputUser = node->firstInput;
    while (inputUser != NULL)
    {
        reduct_rvsdg_user_t* nextInput = inputUser->next;

        reduct_rvsdg_origin_t* outerOrigin = reduct_rvsdg_user_origin(inputUser);
        reduct_rvsdg_node_t* originNode = reduct_rvsdg_origin_node(outerOrigin);

        if (originNode == NULL)
        {
            inputUser = nextInput;
            continue;
        }

        bool isConst = reduct_rvsdg_node_is_constant(originNode);
        bool isPureOp = reduct_optimize_node_is_pure(reduct, originNode);

        bool canSink = isConst;
        if (!canSink && isPureOp)
        {
            canSink = true;
            for (reduct_rvsdg_edge_t* edge = outerOrigin->firstEdge; edge != NULL; edge = edge->next)
            {
                if (reduct_rvsdg_user_node(edge->user) != node)
                {
                    canSink = false;
                    break;
                }
            }
        }

        if (!canSink)
        {
            inputUser = nextInput;
            continue;
        }

        bool sunkAnywhere = false;
        for (reduct_rvsdg_region_t* region = node->firstRegion; region != NULL; region = region->next)
        {
            uint16_t argIndex;
            if (!reduct_rvsdg_node_input_to_argument(node, region, inputUser->index, &argIndex))
            {
                continue;
            }

            reduct_rvsdg_origin_t* arg = reduct_rvsdg_region_argument(region, argIndex);
            if (arg == NULL || arg->edgeCount == 0)
            {
                continue;
            }

            reduct_optimize_clone_node_structure(reduct, originNode, region);
            reduct_optimize_clone_node_connect_edges(reduct, originNode);

            reduct_rvsdg_origin_t* clonedOutput = originNode->output->scratch;
            assert(clonedOutput != NULL);

            if (!isConst)
            {
                for (uint16_t i = 0; i < originNode->inputCount; i++)
                {
                    reduct_rvsdg_origin_t* external = reduct_rvsdg_node_input_origin(originNode, i);
                    if (external == NULL)
                    {
                        continue;
                    }

                    reduct_rvsdg_origin_t* lifted = reduct_rvsdg_region_lift_origin(reduct, region, external);
                    reduct_rvsdg_user_t* newInput = reduct_rvsdg_node_input(reduct_rvsdg_origin_node(clonedOutput), i);

                    reduct_rvsdg_edge_disconnect(newInput->edge);
                    reduct_rvsdg_edge_connect(reduct, lifted, newInput);
                }
            }

            reduct_rvsdg_origin_redirect_users(arg, clonedOutput);
            reduct_rvsdg_region_clear_scratch(region);

            sunkAnywhere = true;
        }

        if (sunkAnywhere)
        {
            if (!reduct_optimize_input_is_dead(node, inputUser->index))
            {
                changed = true;
                inputUser = nextInput;
                continue;
            }

            reduct_optimize_remove_input_arguments(node, inputUser->index);
            reduct_rvsdg_node_remove_input(inputUser);

            if (outerOrigin->edgeCount == 0)
            {
                reduct_rvsdg_node_delete(reduct, originNode);
            }

            changed = true;
            inputUser = nextInput;
            continue;
        }

        inputUser = nextInput;
    }

    return changed;
}

static bool reduct_optimize_is_parallelization_candidate(reduct_t* reduct, reduct_rvsdg_origin_t* origin)
{
    /// @todo Might need some kinda better heuristic or cost model?

    reduct_rvsdg_node_t* node = reduct_rvsdg_origin_node(origin);
    if (node == NULL || !reduct_rvsdg_node_is_opcode(node))
    {
        return false;
    }

    if (!REDUCT_OPCODE_IS_CALL(node->opcode) || REDUCT_OPCODE_IS_FORK(node->opcode))
    {
        return false;
    }

    for (reduct_rvsdg_edge_t* edge = node->output->firstEdge; edge != NULL; edge = edge->next)
    {
        reduct_rvsdg_node_t* consumer = reduct_rvsdg_user_node(edge->user);
        if (consumer == NULL || !reduct_rvsdg_node_is_opcode(consumer))
        {
            return false;
        }
    }

    return true;
}

static bool reduct_optimize_auto_parallelization(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(reduct != NULL);
    assert(node != NULL);

    if (!reduct_rvsdg_node_is_opcode(node))
    {
        return false;
    }

    uint64_t candidates = 0;
    for (uint16_t i = 0; i < node->inputCount; i++)
    {
        if (reduct_optimize_is_parallelization_candidate(reduct, reduct_rvsdg_node_input_origin(node, i)))
        {
            candidates++;
        }
    }

    if (candidates <= 1)
    {
        return false;
    }

    for (uint16_t i = 0; i < node->inputCount; i++)
    {
        reduct_rvsdg_origin_t* origin = reduct_rvsdg_node_input_origin(node, i);
        if (!reduct_optimize_is_parallelization_candidate(reduct, origin))
        {
            continue;
        }

        reduct_rvsdg_node_t* call = reduct_rvsdg_origin_node(origin);
        reduct_opcode_t mode = call->opcode & REDUCT_OPCODE_MODE_CONST;
        call->opcode = REDUCT_OPCODE_FORK | mode;
        candidates--;
    }

    return true;
}

static bool reduct_optimize_commutative_swap(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    if (!reduct_rvsdg_node_is_opcode(node) || !REDUCT_OPCODE_IS_COMMUTATIVE(node->opcode) ||
        !REDUCT_OPCODE_IS_BINARY(node->opcode))
    {
        return false;
    }

    reduct_rvsdg_origin_t* left = reduct_rvsdg_node_input_origin(node, 0);
    reduct_rvsdg_origin_t* right = reduct_rvsdg_node_input_origin(node, 1);

    if (left == NULL || right == NULL)
    {
        return false;
    }

    if (!reduct_rvsdg_origin_constant(left, NULL) || reduct_rvsdg_origin_constant(right, NULL))
    {
        return false;
    }

    reduct_rvsdg_user_t* leftUser = reduct_rvsdg_node_input(node, 0);
    reduct_rvsdg_user_t* rightUser = reduct_rvsdg_node_input(node, 1);

    reduct_rvsdg_edge_disconnect(leftUser->edge);
    reduct_rvsdg_edge_disconnect(rightUser->edge);

    reduct_rvsdg_edge_connect(reduct, right, leftUser);
    reduct_rvsdg_edge_connect(reduct, left, rightUser);
    return true;
}

static bool reduct_optimize_region(reduct_t* reduct, reduct_rvsdg_region_t* region,
    bool (*func)(reduct_t*, reduct_rvsdg_node_t*));

static bool reduct_optimize_region_node(reduct_t* reduct, reduct_rvsdg_node_t* node,
    bool (*func)(reduct_t*, reduct_rvsdg_node_t*))
{
    bool changed = false;

    for (reduct_rvsdg_region_t* sub = node->firstRegion; sub != NULL; sub = sub->next)
    {
        if (reduct_optimize_region(reduct, sub, func))
        {
            changed = true;
        }
    }

    if (node->output->edgeCount == 0)
    {
        reduct_rvsdg_node_delete(reduct, node);
        return true;
    }

    if (func(reduct, node))
    {
        changed = true;
    }

    return changed;
}

static bool reduct_optimize_region(reduct_t* reduct, reduct_rvsdg_region_t* region,
    bool (*func)(reduct_t*, reduct_rvsdg_node_t*))
{
    assert(reduct != NULL);
    assert(region != NULL);
    assert(func != NULL);

    size_t iteration = 0;
    const size_t maxIterations = 1024;

    bool changed = true;
    while (changed && iteration++ < maxIterations)
    {
        changed = false;

        for (reduct_rvsdg_node_t* node = region->firstNode; node != NULL;)
        {
            reduct_rvsdg_node_t* next = node->next;
            if (reduct_optimize_region_node(reduct, node, func))
            {
                changed = true;
            }
            node = next;
        }
    }

    return changed;
}

static void reduct_optimize_simplify(reduct_t* reduct, reduct_rvsdg_region_t* body, reduct_optimize_flags_t flags)
{
    size_t iteration = 0;
    const size_t maxIterations = 1024;

    bool changed = true;
    while (changed && iteration++ < maxIterations)
    {
        changed = false;
        if ((flags & REDUCT_OPTIMIZE_FUNCTION_INLINING) &&
            reduct_optimize_region(reduct, body, reduct_optimize_function_inlining))
        {
            changed = true;
        }
        if ((flags & REDUCT_OPTIMIZE_COMMUTATIVE_SWAP) &&
            reduct_optimize_region(reduct, body, reduct_optimize_commutative_swap))
        {
            changed = true;
        }
        if ((flags & REDUCT_OPTIMIZE_CONSTANT_FOLDING) &&
            reduct_optimize_region(reduct, body, reduct_optimize_constant_folding))
        {
            changed = true;
        }
        if ((flags & REDUCT_OPTIMIZE_ALGEBRAIC_SIMPLIFICATION) &&
            reduct_optimize_region(reduct, body, reduct_optimize_algebraic_simplification))
        {
            changed = true;
        }
        if ((flags & REDUCT_OPTIMIZE_GAMMA_FOLDING) &&
            reduct_optimize_region(reduct, body, reduct_optimize_gamma_folding))
        {
            changed = true;
        }
        if ((flags & REDUCT_OPTIMIZE_COMMON_NODE_ELIMINATION) &&
            reduct_optimize_region(reduct, body, reduct_optimize_common_node_elimination))
        {
            changed = true;
        }
        if ((flags & REDUCT_OPTIMIZE_CONSTANT_FOLDING) &&
            reduct_optimize_region(reduct, body, reduct_optimize_constant_folding))
        {
            changed = true;
        }
        if (flags & REDUCT_OPTIMIZE_DEAD_PORT_ELIMINATION &&
            reduct_optimize_region(reduct, body, reduct_optimize_dead_port_elimination))
        {
            changed = true;
        }
    }
}

static void reduct_optimize_graph(reduct_t* reduct, reduct_rvsdg_node_t* root, reduct_optimize_flags_t flags)
{
    if (root->type != REDUCT_RVSDG_NODE_TYPE_LAMBDA)
    {
        return;
    }

    reduct_rvsdg_region_t* body = root->firstRegion;
    if (body == NULL)
    {
        return;
    }

    reduct_optimize_simplify(reduct, body, flags);

    if (flags & REDUCT_OPTIMIZE_INVARIANT_CODE_MOTION)
    {
        reduct_optimize_region(reduct, body, reduct_optimize_invariant_code_motion_push);
    }

    reduct_optimize_simplify(reduct, body, flags);

    if (flags & REDUCT_OPTIMIZE_INVARIANT_CODE_MOTION)
    {
        reduct_optimize_region(reduct, body, reduct_optimize_invariant_code_motion_pull);
    }

    reduct_optimize_simplify(reduct, body, flags);

    if (flags & REDUCT_OPTIMIZE_INVARIANT_CODE_MOTION)
    {
        reduct_optimize_region(reduct, body, reduct_optimize_invariant_code_motion_pull);
    }

    if (flags & REDUCT_OPTIMIZE_AUTO_PARALLELIZATION)
    {
        reduct_optimize_region(reduct, body, reduct_optimize_auto_parallelization);
    }
}

REDUCT_API void reduct_optimize(reduct_t* reduct, reduct_handle_t handle, reduct_optimize_flags_t flags)
{
    assert(reduct != NULL);

    if (flags == REDUCT_OPTIMIZE_NONE)
    {
        return;
    }

    if (!REDUCT_HANDLE_IS_RVSDG_NODE(handle))
    {
        return;
    }

    reduct_rvsdg_node_t* node = REDUCT_HANDLE_TO_RVSDG_NODE(handle);
    reduct_optimize_graph(reduct, node, flags);
    reduct->global->optimize.lastFlags = flags;
}
