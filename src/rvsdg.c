#include <reduct/core.h>
#include <reduct/dump.h>
#include <reduct/function.h>
#include <reduct/handle.h>
#include <reduct/inst.h>
#include <reduct/list.h>
#include <reduct/rvsdg.h>

#include <assert.h>
#include <stdio.h>
#include <string.h>

static reduct_rvsdg_edge_t* reduct_rvsdg_edge_alloc(reduct_t* reduct)
{
    reduct_item_t* item = reduct_item_new(reduct);
    item->type = REDUCT_ITEM_TYPE_RVSDG_EDGE;
    reduct_rvsdg_edge_t* edge = &item->rvsdgEdge;
    memset(edge, 0, sizeof(reduct_rvsdg_edge_t));
    return edge;
}

static reduct_rvsdg_origin_t* reduct_rvsdg_origin_alloc(reduct_t* reduct)
{
    reduct_item_t* item = reduct_item_new(reduct);
    item->type = REDUCT_ITEM_TYPE_RVSDG_ORIGIN;
    reduct_rvsdg_origin_t* origin = &item->rvsdgOrigin;
    memset(origin, 0, sizeof(reduct_rvsdg_origin_t));
    return origin;
}

static reduct_rvsdg_user_t* reduct_rvsdg_user_alloc(reduct_t* reduct)
{
    reduct_item_t* item = reduct_item_new(reduct);
    item->type = REDUCT_ITEM_TYPE_RVSDG_USER;
    reduct_rvsdg_user_t* user = &item->rvsdgUser;
    memset(user, 0, sizeof(reduct_rvsdg_user_t));
    return user;
}

static reduct_rvsdg_region_t* reduct_rvsdg_region_alloc(reduct_t* reduct)
{
    reduct_item_t* item = reduct_item_new(reduct);
    item->type = REDUCT_ITEM_TYPE_RVSDG_REGION;
    reduct_rvsdg_region_t* region = &item->rvsdgRegion;
    memset(region, 0, sizeof(reduct_rvsdg_region_t));
    return region;
}

static void reduct_rvsdg_origin_link(reduct_rvsdg_edge_t* edge, reduct_rvsdg_origin_t* origin)
{
    edge->origin = origin;
    edge->prev = NULL;
    edge->next = origin->firstEdge;
    if (origin->firstEdge != NULL)
    {
        origin->firstEdge->prev = edge;
    }
    origin->firstEdge = edge;
    origin->edgeCount++;
}

static void reduct_rvsdg_origin_unlink(reduct_rvsdg_edge_t* edge)
{
    reduct_rvsdg_origin_t* origin = edge->origin;
    assert(origin != NULL);

    if (edge->prev != NULL)
    {
        edge->prev->next = edge->next;
    }
    else
    {
        origin->firstEdge = edge->next;
    }
    if (edge->next != NULL)
    {
        edge->next->prev = edge->prev;
    }
    origin->edgeCount--;

    edge->origin = NULL;
    edge->next = NULL;
    edge->prev = NULL;
}

REDUCT_API void reduct_rvsdg_edge_connect(reduct_t* reduct, reduct_rvsdg_origin_t* origin, reduct_rvsdg_user_t* user)
{
    assert(origin != NULL);
    assert(user != NULL);
    assert(user->edge == NULL);

    reduct_rvsdg_edge_t* edge = reduct_rvsdg_edge_alloc(reduct);
    edge->user = user;
    user->edge = edge;
    reduct_rvsdg_origin_link(edge, origin);
}

REDUCT_API void reduct_rvsdg_edge_disconnect(reduct_rvsdg_edge_t* edge)
{
    if (edge == NULL || edge->origin == NULL)
    {
        return;
    }

    if (edge->user != NULL)
    {
        edge->user->edge = NULL;
    }

    reduct_rvsdg_origin_unlink(edge);
}

REDUCT_API void reduct_rvsdg_edge_redirect(reduct_rvsdg_edge_t* edge, reduct_rvsdg_origin_t* newOrigin)
{
    if (edge == NULL || edge->origin == NULL)
    {
        return;
    }

    reduct_rvsdg_origin_unlink(edge);
    reduct_rvsdg_origin_link(edge, newOrigin);
}

REDUCT_API void reduct_rvsdg_origin_redirect_users(reduct_rvsdg_origin_t* origin, reduct_rvsdg_origin_t* newOrigin)
{
    if (origin == newOrigin)
    {
        return;
    }

    reduct_rvsdg_edge_t* edge = origin->firstEdge;
    while (edge != NULL)
    {
        reduct_rvsdg_edge_t* next = edge->next;
        reduct_rvsdg_edge_redirect(edge, newOrigin);
        edge = next;
    }
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new(reduct_t* reduct)
{
    reduct_item_t* item = reduct_item_new(reduct);
    item->type = REDUCT_ITEM_TYPE_RVSDG_NODE;
    reduct_rvsdg_node_t* node = &item->rvsdgNode;
    memset(node, 0, sizeof(reduct_rvsdg_node_t));

    node->output = reduct_rvsdg_origin_alloc(reduct);
    node->output->ownerKind = REDUCT_RVSDG_OWNER_NODE;
    node->output->node = node;
    return node;
}

REDUCT_API reduct_rvsdg_user_t* reduct_rvsdg_node_add_input(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(node != NULL);

    reduct_rvsdg_user_t* user = reduct_rvsdg_user_alloc(reduct);
    user->ownerKind = REDUCT_RVSDG_OWNER_NODE;
    user->node = node;
    user->index = node->inputCount++;

    if (node->firstInput == NULL)
    {
        node->firstInput = user;
        return user;
    }

    reduct_rvsdg_user_t* last = node->firstInput;
    while (last->next != NULL)
    {
        last = last->next;
    }
    last->next = user;
    return user;
}

REDUCT_API reduct_rvsdg_user_t* reduct_rvsdg_node_connect_input(reduct_t* reduct, reduct_rvsdg_node_t* node,
    reduct_rvsdg_origin_t* origin)
{
    assert(origin != NULL);

    reduct_rvsdg_user_t* input = reduct_rvsdg_node_add_input(reduct, node);
    reduct_rvsdg_edge_connect(reduct, origin, input);
    return input;
}

REDUCT_API bool reduct_rvsdg_node_remove_input(reduct_rvsdg_user_t* user)
{
    if (user == NULL || user->ownerKind != REDUCT_RVSDG_OWNER_NODE || user->node == NULL)
    {
        return false;
    }

    reduct_rvsdg_node_t* node = user->node;
    reduct_rvsdg_edge_disconnect(user->edge);

    reduct_rvsdg_user_t* prev = NULL;
    reduct_rvsdg_user_t* curr = node->firstInput;
    while (curr != NULL && curr != user)
    {
        prev = curr;
        curr = curr->next;
    }

    if (curr == NULL)
    {
        return false;
    }

    reduct_rvsdg_user_t* next = user->next;
    if (prev == NULL)
    {
        node->firstInput = next;
    }
    else
    {
        prev->next = next;
    }

    node->inputCount--;
    for (curr = next; curr != NULL; curr = curr->next)
    {
        curr->index--;
    }

    user->next = NULL;
    return true;
}

REDUCT_API reduct_rvsdg_region_t* reduct_rvsdg_node_add_region(reduct_t* reduct, reduct_rvsdg_node_t* node)
{
    assert(node != NULL);

    reduct_rvsdg_region_t* region = reduct_rvsdg_region_alloc(reduct);
    region->node = node;
    region->result = reduct_rvsdg_user_alloc(reduct);
    region->result->ownerKind = REDUCT_RVSDG_OWNER_REGION;
    region->result->region = region;

    if (node->firstRegion == NULL)
    {
        node->firstRegion = region;
    }
    else
    {
        reduct_rvsdg_region_t* last = node->firstRegion;
        while (last->next != NULL)
        {
            last = last->next;
        }
        last->next = region;
    }

    node->regionCount++;
    return region;
}

REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_region_add_argument(reduct_t* reduct, reduct_rvsdg_region_t* region)
{
    assert(region != NULL);

    reduct_rvsdg_origin_t* origin = reduct_rvsdg_origin_alloc(reduct);
    origin->ownerKind = REDUCT_RVSDG_OWNER_REGION;
    origin->region = region;
    origin->index = region->argumentCount++;

    if (region->firstArgument == NULL)
    {
        region->firstArgument = origin;
        return origin;
    }

    reduct_rvsdg_origin_t* last = region->firstArgument;
    while (last->next != NULL)
    {
        last = last->next;
    }
    last->next = origin;
    return origin;
}

REDUCT_API bool reduct_rvsdg_region_remove_argument(reduct_rvsdg_origin_t* origin)
{
    if (origin == NULL || origin->ownerKind != REDUCT_RVSDG_OWNER_REGION || origin->region == NULL)
    {
        return false;
    }

    if (origin->edgeCount > 0)
    {
        return false;
    }

    reduct_rvsdg_region_t* region = origin->region;

    reduct_rvsdg_origin_t* prev = NULL;
    reduct_rvsdg_origin_t* curr = region->firstArgument;
    while (curr != NULL && curr != origin)
    {
        prev = curr;
        curr = curr->next;
    }

    if (curr == NULL)
    {
        return false;
    }

    reduct_rvsdg_origin_t* next = origin->next;
    if (prev == NULL)
    {
        region->firstArgument = next;
    }
    else
    {
        prev->next = next;
    }

    region->argumentCount--;
    for (curr = next; curr != NULL; curr = curr->next)
    {
        curr->index--;
    }

    origin->next = NULL;
    return true;
}

REDUCT_API void reduct_rvsdg_region_add_node(reduct_rvsdg_region_t* region, reduct_rvsdg_node_t* node)
{
    assert(region != NULL);
    assert(node != NULL);

    node->region = region;
    node->next = NULL;

    if (region->lastNode != NULL)
    {
        region->lastNode->next = node;
    }
    else
    {
        region->firstNode = node;
    }
    region->lastNode = node;
}

REDUCT_API void reduct_rvsdg_region_remove_node(reduct_rvsdg_node_t* node)
{
    if (node == NULL || node->region == NULL)
    {
        return;
    }

    reduct_rvsdg_region_t* region = node->region;

    reduct_rvsdg_node_t* prev = NULL;
    reduct_rvsdg_node_t* curr = region->firstNode;
    while (curr != NULL && curr != node)
    {
        prev = curr;
        curr = curr->next;
    }

    if (curr == NULL)
    {
        return;
    }

    if (prev != NULL)
    {
        prev->next = node->next;
    }
    else
    {
        region->firstNode = node->next;
    }

    if (node->next == NULL)
    {
        region->lastNode = prev;
    }

    node->next = NULL;
    node->region = NULL;
}

REDUCT_API void reduct_rvsdg_node_delete(struct reduct* reduct, reduct_rvsdg_node_t* node)
{
    if (node == NULL)
    {
        return;
    }

    for (reduct_rvsdg_region_t* region = node->firstRegion; region != NULL; region = region->next)
    {
        reduct_rvsdg_node_t* curr = region->firstNode;
        while (curr != NULL)
        {
            reduct_rvsdg_node_t* next = curr->next;
            reduct_rvsdg_node_delete(reduct, curr);
            curr = next;
        }

        reduct_rvsdg_edge_disconnect(region->result->edge);

        for (reduct_rvsdg_origin_t* arg = region->firstArgument; arg != NULL; arg = arg->next)
        {
            while (arg->firstEdge != NULL)
            {
                reduct_rvsdg_edge_disconnect(arg->firstEdge);
            }
        }
    }

    for (reduct_rvsdg_user_t* input = node->firstInput; input != NULL; input = input->next)
    {
        reduct_rvsdg_origin_t* origin = reduct_rvsdg_user_origin(input);
        reduct_rvsdg_node_t* producer = origin != NULL ? reduct_rvsdg_origin_node(origin) : NULL;

        reduct_rvsdg_edge_disconnect(input->edge);

        if (producer != NULL && producer != node && origin->edgeCount == 0)
        {
            reduct_rvsdg_node_delete(reduct, producer);
        }
    }

    while (node->output->firstEdge != NULL)
    {
        reduct_rvsdg_edge_disconnect(node->output->firstEdge);
    }

    reduct_rvsdg_region_remove_node(node);
}

REDUCT_API bool reduct_rvsdg_node_is_identical(struct reduct* reduct, reduct_rvsdg_node_t* nodeA,
    reduct_rvsdg_node_t* nodeB)
{
    if (nodeA == nodeB)
    {
        return true;
    }

    if (nodeA->type != nodeB->type || nodeA->inputCount != nodeB->inputCount || nodeA->flags != nodeB->flags)
    {
        return false;
    }

    if (reduct_rvsdg_node_is_opcode(nodeA))
    {
        if (nodeA->opcode != nodeB->opcode)
        {
            return false;
        }
    }
    else if (reduct_rvsdg_node_is_constant(nodeA))
    {
        if (!reduct_handle_is_equal(reduct, nodeA->constant, nodeB->constant))
        {
            return false;
        }
    }
    else
    {
        return false;
    }

    for (uint16_t i = 0; i < nodeA->inputCount; i++)
    {
        if (reduct_rvsdg_node_input_origin(nodeA, i) != reduct_rvsdg_node_input_origin(nodeB, i))
        {
            return false;
        }
    }

    return true;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_opcode(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_opcode_t opcode)
{
    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new(reduct);
    node->type = REDUCT_RVSDG_NODE_TYPE_SIMPLE_OPCODE;
    node->opcode = REDUCT_OPCODE_BASE(opcode);
    if (region != NULL)
    {
        reduct_rvsdg_region_add_node(region, node);
    }
    return node;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_constant(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_handle_t constant)
{
    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new(reduct);
    node->type = REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST;
    node->constant = constant;
    if (region != NULL)
    {
        reduct_rvsdg_region_add_node(region, node);
    }
    return node;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_unary(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_opcode_t opcode, reduct_rvsdg_origin_t* input)
{
    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new_simple_opcode(reduct, region, opcode);
    reduct_rvsdg_node_connect_input(reduct, node, input);
    return node;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_binary(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_opcode_t opcode, reduct_rvsdg_origin_t* left, reduct_rvsdg_origin_t* right)
{
    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new_simple_opcode(reduct, region, opcode);
    reduct_rvsdg_node_connect_input(reduct, node, left);
    reduct_rvsdg_node_connect_input(reduct, node, right);
    return node;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_ternary(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_opcode_t opcode, reduct_rvsdg_origin_t* a, reduct_rvsdg_origin_t* b, reduct_rvsdg_origin_t* c)
{
    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new_simple_opcode(reduct, region, opcode);
    reduct_rvsdg_node_connect_input(reduct, node, a);
    reduct_rvsdg_node_connect_input(reduct, node, b);
    reduct_rvsdg_node_connect_input(reduct, node, c);
    return node;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_lambda(reduct_t* reduct, reduct_rvsdg_region_t* region)
{
    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new(reduct);
    node->type = REDUCT_RVSDG_NODE_TYPE_LAMBDA;
    reduct_rvsdg_node_add_region(reduct, node);

    if (region != NULL)
    {
        reduct_rvsdg_region_add_node(region, node);
    }
    return node;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_phi(reduct_t* reduct, reduct_rvsdg_region_t* region)
{
    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new(reduct);
    node->type = REDUCT_RVSDG_NODE_TYPE_PHI;
    reduct_rvsdg_node_add_region(reduct, node);

    if (region != NULL)
    {
        reduct_rvsdg_region_add_node(region, node);
    }
    return node;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_gamma(reduct_t* reduct, reduct_rvsdg_region_t* region)
{
    reduct_rvsdg_node_t* node = reduct_rvsdg_node_new(reduct);
    node->type = REDUCT_RVSDG_NODE_TYPE_GAMMA;

    reduct_rvsdg_node_add_input(reduct, node);

    for (uint8_t i = 0; i < 2; i++)
    {
        reduct_rvsdg_node_add_region(reduct, node);
    }

    if (region != NULL)
    {
        reduct_rvsdg_region_add_node(region, node);
    }
    return node;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_call(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_rvsdg_origin_t* callable)
{
    reduct_rvsdg_node_t* call = reduct_rvsdg_node_new_simple_opcode(reduct, region, REDUCT_OPCODE_CALL);
    reduct_rvsdg_node_connect_input(reduct, call, callable);
    return call;
}

static const reduct_rvsdg_node_info_t rvsdgNodeInfoTable[] = {
    [REDUCT_RVSDG_NODE_TYPE_INVALID] = {"INVALID", 0},
    [REDUCT_RVSDG_NODE_TYPE_SIMPLE_OPCODE] = {"OPCODE", 0},
    [REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST] = {"CONST", 0},
    [REDUCT_RVSDG_NODE_TYPE_GAMMA] = {"GAMMA", 1},
    [REDUCT_RVSDG_NODE_TYPE_LAMBDA] = {"LAMBDA", 0},
    [REDUCT_RVSDG_NODE_TYPE_PHI] = {"PHI", 0},
};

REDUCT_API const reduct_rvsdg_node_info_t* reduct_rvsdg_node_get_info(reduct_rvsdg_node_type_t type)
{
    if (REDUCT_UNLIKELY(type >= REDUCT_ARRAY_SIZE(rvsdgNodeInfoTable)))
    {
        return &rvsdgNodeInfoTable[REDUCT_RVSDG_NODE_TYPE_INVALID];
    }
    return &rvsdgNodeInfoTable[type];
}

REDUCT_API reduct_rvsdg_user_t* reduct_rvsdg_node_input(reduct_rvsdg_node_t* node, uint16_t index)
{
    assert(node != NULL);

    for (reduct_rvsdg_user_t* input = node->firstInput; input != NULL; input = input->next)
    {
        if (input->index == index)
        {
            return input;
        }
    }
    return NULL;
}

REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_node_input_origin(reduct_rvsdg_node_t* node, uint16_t index)
{
    reduct_rvsdg_user_t* input = reduct_rvsdg_node_input(node, index);
    return input != NULL ? reduct_rvsdg_user_origin(input) : NULL;
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_input_node(reduct_rvsdg_node_t* node, uint16_t index)
{
    reduct_rvsdg_origin_t* origin = reduct_rvsdg_node_input_origin(node, index);
    return origin != NULL ? reduct_rvsdg_origin_node(origin) : NULL;
}

REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_node_input_source(reduct_rvsdg_node_t* node, uint16_t index)
{
    return reduct_rvsdg_origin_resolve(reduct_rvsdg_node_input_origin(node, index));
}

REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_input_source_node(reduct_rvsdg_node_t* node, uint16_t index)
{
    reduct_rvsdg_origin_t* origin = reduct_rvsdg_node_input_source(node, index);
    return origin != NULL ? reduct_rvsdg_origin_node(origin) : NULL;
}

REDUCT_API bool reduct_rvsdg_origin_constant(reduct_rvsdg_origin_t* origin, reduct_handle_t* outConstant)
{
    if (origin == NULL)
    {
        return false;
    }

    reduct_rvsdg_node_t* node = reduct_rvsdg_origin_node(origin);
    if (node == NULL || !reduct_rvsdg_node_is_constant(node))
    {
        return false;
    }

    if (outConstant != NULL)
    {
        *outConstant = node->constant;
    }
    return true;
}

REDUCT_API bool reduct_rvsdg_node_input_constant(reduct_rvsdg_node_t* node, uint16_t index,
    reduct_handle_t* outConstant)
{
    return reduct_rvsdg_origin_constant(reduct_rvsdg_node_input_origin(node, index), outConstant);
}

REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_region_argument(reduct_rvsdg_region_t* region, uint16_t index)
{
    assert(region != NULL);

    for (reduct_rvsdg_origin_t* arg = region->firstArgument; arg != NULL; arg = arg->next)
    {
        if (arg->index == index)
        {
            return arg;
        }
    }
    return NULL;
}

REDUCT_API uint16_t reduct_rvsdg_region_capture_count(reduct_rvsdg_region_t* region)
{
    assert(region != NULL);

    if (region->node == NULL)
    {
        return 0;
    }

    if (!reduct_rvsdg_node_is_structural(region->node) || reduct_rvsdg_node_is_gamma(region->node))
    {
        return 0;
    }
    return region->node->inputCount;
}

REDUCT_API uint16_t reduct_rvsdg_region_parameter_count(reduct_rvsdg_region_t* region)
{
    assert(region != NULL);

    if (region->node == NULL || !reduct_rvsdg_node_is_lambda(region->node))
    {
        return 0;
    }
    return (uint16_t)(region->argumentCount - reduct_rvsdg_region_capture_count(region));
}

REDUCT_API bool reduct_rvsdg_region_parameter_index(reduct_rvsdg_region_t* region, uint16_t argIndex,
    uint16_t* outParameterIndex)
{
    assert(region != NULL);

    if (region->node == NULL || !reduct_rvsdg_node_is_lambda(region->node))
    {
        return false;
    }

    if (argIndex >= reduct_rvsdg_region_parameter_count(region))
    {
        return false;
    }

    if (outParameterIndex != NULL)
    {
        *outParameterIndex = argIndex;
    }
    return true;
}

REDUCT_API bool reduct_rvsdg_region_capture_index(reduct_rvsdg_region_t* region, uint16_t argIndex,
    uint16_t* outCaptureIndex)
{
    assert(region != NULL);

    uint16_t captureCount = reduct_rvsdg_region_capture_count(region);
    if (captureCount == 0)
    {
        return false;
    }

    uint16_t base = (uint16_t)(region->argumentCount - captureCount);
    if (argIndex < base)
    {
        return false;
    }

    if (outCaptureIndex != NULL)
    {
        *outCaptureIndex = (uint16_t)(argIndex - base);
    }
    return true;
}

REDUCT_API bool reduct_rvsdg_region_is_recur_argument(reduct_rvsdg_region_t* region, uint16_t argIndex)
{
    assert(region != NULL);

    if (region->node == NULL || !reduct_rvsdg_node_is_phi(region->node))
    {
        return false;
    }

    uint16_t recurSlots = (uint16_t)(region->argumentCount - region->node->inputCount);
    return argIndex < recurSlots;
}

REDUCT_API uint16_t reduct_rvsdg_node_lambda_arity(reduct_rvsdg_node_t* lambda)
{
    assert(lambda != NULL);

    if (!reduct_rvsdg_node_is_lambda(lambda) || lambda->firstRegion == NULL)
    {
        return 0;
    }
    return reduct_rvsdg_region_parameter_count(lambda->firstRegion);
}

REDUCT_API reduct_rvsdg_region_t* reduct_rvsdg_node_gamma_region(reduct_rvsdg_node_t* gamma, bool truthy)
{
    assert(gamma != NULL);

    if (!reduct_rvsdg_node_is_gamma(gamma) || gamma->firstRegion == NULL)
    {
        return NULL;
    }
    return truthy ? gamma->firstRegion->next : gamma->firstRegion;
}

REDUCT_API bool reduct_rvsdg_node_input_to_argument(reduct_rvsdg_node_t* node, reduct_rvsdg_region_t* region,
    uint16_t inputIndex, uint16_t* outArgIndex)
{
    assert(node != NULL);
    assert(region != NULL);
    assert(region->node == node);

    if (region->node != node)
    {
        return false;
    }

    uint16_t argIndex;
    switch (node->type)
    {
    case REDUCT_RVSDG_NODE_TYPE_GAMMA:
    {
        const reduct_rvsdg_node_info_t* info = reduct_rvsdg_node_get_info(node->type);
        if (inputIndex < info->dataInputOffset)
        {
            return false;
        }
        argIndex = (uint16_t)(inputIndex - info->dataInputOffset);
        break;
    }
    case REDUCT_RVSDG_NODE_TYPE_LAMBDA:
    case REDUCT_RVSDG_NODE_TYPE_PHI:
    {
        argIndex = (uint16_t)((region->argumentCount - node->inputCount) + inputIndex);
        break;
    }
    default:
        return false;
    }

    if (outArgIndex != NULL)
    {
        *outArgIndex = argIndex;
    }
    return true;
}

REDUCT_API bool reduct_rvsdg_region_argument_to_input(reduct_rvsdg_region_t* region, uint16_t argIndex,
    uint16_t* outInputIndex)
{
    assert(region != NULL);

    if (region->node == NULL)
    {
        return false;
    }

    reduct_rvsdg_node_t* node = region->node;
    uint16_t inputIndex;
    switch (node->type)
    {
    case REDUCT_RVSDG_NODE_TYPE_GAMMA:
    {
        const reduct_rvsdg_node_info_t* info = reduct_rvsdg_node_get_info(node->type);
        inputIndex = (uint16_t)(argIndex + info->dataInputOffset);
        break;
    }
    case REDUCT_RVSDG_NODE_TYPE_LAMBDA:
    case REDUCT_RVSDG_NODE_TYPE_PHI:
    {
        uint16_t base = (uint16_t)(region->argumentCount - node->inputCount);
        if (argIndex < base)
        {
            return false;
        }
        inputIndex = (uint16_t)(argIndex - base);
        break;
    }
    default:
        return false;
    }

    if (outInputIndex != NULL)
    {
        *outInputIndex = inputIndex;
    }
    return true;
}

REDUCT_API bool reduct_rvsdg_region_is_ancestor_or_same(reduct_rvsdg_region_t* region, reduct_rvsdg_region_t* ancestor)
{
    while (region != NULL)
    {
        if (region == ancestor)
        {
            return true;
        }
        region = reduct_rvsdg_region_parent(region);
    }
    return false;
}

REDUCT_API bool reduct_rvsdg_node_is_recur_origin(reduct_rvsdg_node_t* node, reduct_rvsdg_origin_t* origin)
{
    if (!reduct_rvsdg_node_is_phi(node) || !reduct_rvsdg_origin_is_argument(origin))
    {
        return false;
    }

    reduct_rvsdg_region_t* region = origin->region;
    if (region->node != node)
    {
        return false;
    }
    return reduct_rvsdg_region_is_recur_argument(region, origin->index);
}

REDUCT_API bool reduct_rvsdg_node_is_inside_phi(reduct_rvsdg_node_t* node)
{
    return node->region != NULL && node->region->node != NULL && reduct_rvsdg_node_is_phi(node->region->node);
}

REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_origin_resolve(reduct_rvsdg_origin_t* origin)
{
    while (origin != NULL && reduct_rvsdg_origin_is_argument(origin))
    {
        reduct_rvsdg_region_t* region = origin->region;
        reduct_rvsdg_node_t* node = region->node;

        if (node == NULL || reduct_rvsdg_node_is_phi(node))
        {
            break;
        }

        uint16_t inputIndex;
        if (!reduct_rvsdg_region_argument_to_input(region, origin->index, &inputIndex))
        {
            break;
        }

        reduct_rvsdg_origin_t* inputOrigin = reduct_rvsdg_node_input_origin(node, inputIndex);
        if (inputOrigin == NULL)
        {
            break;
        }

        origin = inputOrigin;
    }

    return origin;
}

static reduct_rvsdg_origin_t* reduct_rvsdg_redirection_origin(reduct_rvsdg_user_t* user, reduct_rvsdg_region_t* inner,
    reduct_rvsdg_origin_t* recurArg, reduct_rvsdg_origin_t* phiOut)
{
    bool internal = reduct_rvsdg_region_is_ancestor_or_same(reduct_rvsdg_user_region(user), inner);
    return internal ? recurArg : phiOut;
}

REDUCT_API void reduct_rvsdg_node_phi_wrap_lambda(reduct_t* reduct, reduct_rvsdg_node_t* lambda)
{
    if (lambda->region == NULL || lambda->region->node == NULL)
    {
        return;
    }
    if (reduct_rvsdg_node_is_phi(lambda->region->node))
    {
        return;
    }

    reduct_rvsdg_region_t* parentRegion = lambda->region;
    reduct_rvsdg_node_t* phi = reduct_rvsdg_node_new_phi(reduct, parentRegion);
    reduct_rvsdg_region_t* phiRegion = phi->firstRegion;

    reduct_rvsdg_region_remove_node(lambda);
    reduct_rvsdg_region_add_node(phiRegion, lambda);
    reduct_rvsdg_edge_connect(reduct, lambda->output, phiRegion->result);

    reduct_rvsdg_origin_t* recurArg = reduct_rvsdg_region_add_argument(reduct, phiRegion);

    for (reduct_rvsdg_user_t* input = lambda->firstInput; input != NULL; input = input->next)
    {
        reduct_rvsdg_origin_t* outerValue = reduct_rvsdg_user_origin(input);

        reduct_rvsdg_node_connect_input(reduct, phi, outerValue);

        reduct_rvsdg_origin_t* phiArg = reduct_rvsdg_region_add_argument(reduct, phiRegion);
        reduct_rvsdg_edge_redirect(input->edge, phiArg);
    }

    reduct_rvsdg_origin_t* phiOut = phi->output;
    reduct_rvsdg_edge_t* edge = lambda->output->firstEdge;
    while (edge != NULL)
    {
        reduct_rvsdg_edge_t* next = edge->next;
        if (reduct_rvsdg_edge_user(edge) != phiRegion->result)
        {
            reduct_rvsdg_origin_t* newOrigin =
                reduct_rvsdg_redirection_origin(reduct_rvsdg_edge_user(edge), phiRegion, recurArg, phiOut);
            reduct_rvsdg_edge_redirect(edge, newOrigin);
        }
        edge = next;
    }
}

REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_region_lift_origin(reduct_t* reduct, reduct_rvsdg_region_t* region,
    reduct_rvsdg_origin_t* outerValue)
{
    assert(outerValue != NULL);

    if (region == NULL || region->node == NULL)
    {
        return outerValue;
    }

    reduct_rvsdg_node_t* node = region->node;

    if (reduct_rvsdg_node_is_phi(node) && reduct_rvsdg_origin_node(outerValue) == node)
    {
        return reduct_rvsdg_region_argument(region, outerValue->index);
    }

    const reduct_rvsdg_node_info_t* info = reduct_rvsdg_node_get_info(node->type);
    reduct_rvsdg_user_t* input = node->firstInput;
    while (input != NULL)
    {
        if (reduct_rvsdg_user_origin(input) == outerValue && input->index >= info->dataInputOffset)
        {
            break;
        }
        input = input->next;
    }

    if (input == NULL)
    {
        reduct_rvsdg_node_connect_input(reduct, node, outerValue);

        reduct_rvsdg_origin_t* resultArg = NULL;
        for (reduct_rvsdg_region_t* current = node->firstRegion; current != NULL; current = current->next)
        {
            reduct_rvsdg_origin_t* arg = reduct_rvsdg_region_add_argument(reduct, current);
            if (current == region)
            {
                resultArg = arg;
            }
        }
        return resultArg;
    }

    uint16_t argIndex;
    bool mapped = reduct_rvsdg_node_input_to_argument(node, region, input->index, &argIndex);
    assert(mapped);
    return mapped ? reduct_rvsdg_region_argument(region, argIndex) : NULL;
}

REDUCT_API void reduct_rvsdg_region_clear_scratch(reduct_rvsdg_region_t* region)
{
    if (region == NULL)
    {
        return;
    }

    for (reduct_rvsdg_origin_t* arg = region->firstArgument; arg != NULL; arg = arg->next)
    {
        arg->scratch = NULL;
    }

    for (reduct_rvsdg_node_t* node = region->firstNode; node != NULL; node = node->next)
    {
        node->output->scratch = NULL;
        for (reduct_rvsdg_region_t* sub = node->firstRegion; sub != NULL; sub = sub->next)
        {
            reduct_rvsdg_region_clear_scratch(sub);
        }
    }
}
