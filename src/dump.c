#include <reduct/dump.h>
#include <reduct/handle.h>
#include <reduct/inst.h>
#include <reduct/item.h>
#include <reduct/number.h>
#include <reduct/opcode.h>
#include <reduct/optimize.h>
#include <reduct/scratch.h>
#include <reduct/string.h>

static void reduct_dump_print_handle(reduct_handle_t handle, FILE* out)
{
    if (REDUCT_HANDLE_IS_NUMBER(handle))
    {
        char text[REDUCT_NUMBER_MAX_LENGTH + 1];
        reduct_number_format(text, sizeof(text), REDUCT_HANDLE_TO_NUMBER(handle));
        fputs(text, out);
    }
    else if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = REDUCT_HANDLE_TO_STRING(handle);
        if (string->flags & REDUCT_STRING_FLAG_QUOTED)
        {
            fprintf(out, "\"%.*s\"", (int)string->length, string->chars);
        }
        else if (string->length != 0)
        {
            fprintf(out, "%.*s", (int)string->length, string->chars);
        }
        else
        {
            fprintf(out, "<%s>", REDUCT_HANDLE_GET_TYPE_STRING(handle));
        }
    }
    else if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        fprintf(out, "(");
        for (uint32_t i = 0; i < list->length; ++i)
        {
            reduct_dump_print_handle(list->handles[i], out);
            if (i < list->length - 1)
            {
                fprintf(out, " ");
            }
        }
        fprintf(out, ")");
    }
    else if (REDUCT_HANDLE_IS_FUNCTION(handle))
    {
        fprintf(out, "(function %p)", (void*)REDUCT_HANDLE_TO_FUNCTION(handle));
    }
    else
    {
        fprintf(out, "(%s)", REDUCT_HANDLE_GET_TYPE_STRING(handle));
    }
}

static void reduct_dump_print_const(reduct_function_t* function, uint16_t index, FILE* out)
{
    if (index < function->captureCount)
    {
        fprintf(out, "(capture)");
        return;
    }

    uint16_t staticIndex = (uint16_t)(index - function->captureCount);
    if (staticIndex < function->constantCount)
    {
        reduct_dump_print_handle(function->constants[staticIndex], out);
    }
    else
    {
        fprintf(out, "(none)");
    }
}

static void reduct_dump_internal(reduct_t* reduct, reduct_function_t* function, FILE* out)
{
    assert(reduct != NULL);
    assert(function != NULL);
    assert(out != NULL);

    if (reduct == NULL || function == NULL || out == NULL)
    {
        return;
    }

    uint32_t slotCount = (uint32_t)function->captureCount + (uint32_t)function->constantCount;

    fprintf(out, "================================================================================\n");
    fprintf(out, "Function: %p\n", (void*)function);
    fprintf(out, "Arity: %u\n", (unsigned int)function->arity);
    fprintf(out, "Instruction count: %u\n", (unsigned int)function->instCount);
    fprintf(out, "Capture count: %u\n", (unsigned int)function->captureCount);
    fprintf(out, "Static constant count: %u\n", (unsigned int)function->constantCount);
    fprintf(out, "Register count: %u\n", (unsigned int)function->registerCount);
    fprintf(out, "--------------------------------------------------------------------------------\n");

    for (size_t i = 0; i < function->instCount; ++i)
    {
        reduct_inst_t inst = function->insts[i];
        reduct_opcode_t op = REDUCT_INST_GET_OP(inst);
        bool isConst = (op & REDUCT_OPCODE_MODE_CONST) != 0;
        uint32_t a = REDUCT_INST_GET_A(inst);
        uint32_t b = REDUCT_INST_GET_B(inst);
        uint32_t c = REDUCT_INST_GET_C(inst);
        int32_t sax = REDUCT_INST_GET_SAX(inst);

        const char* name = REDUCT_OPCODE_GET_NAME(op);
        const reduct_opcode_layout_t layout = REDUCT_OPCODE_GET_LAYOUT(op);

        fprintf(out, "[%04u] %-12s ", (unsigned int)i, name);

        switch (layout)
        {
        case REDUCT_OPCODE_LAYOUT_AB_RANGE:
            fprintf(out, "R%-5u %-6u", a, b);
            break;
        case REDUCT_OPCODE_LAYOUT_SAX:
            fprintf(out, "%-6d %-6s %-6s", sax, "", "");
            break;
        case REDUCT_OPCODE_LAYOUT_SAXC:
            fprintf(out, "%-6d %-6s R%-5u", sax, "", c);
            break;
        case REDUCT_OPCODE_LAYOUT_ABC_RANGE:
            fprintf(out, "R%-5u %-6u %c%-5u", a, b, isConst ? 'K' : 'R', c);
            break;
        case REDUCT_OPCODE_LAYOUT_C:
            fprintf(out, "%c%-5u %-6s %-6s", isConst ? 'K' : 'R', c, "", "");
            break;
        case REDUCT_OPCODE_LAYOUT_AC:
            fprintf(out, "R%-5u %-6s %c%-5u", a, "", isConst ? 'K' : 'R', c);
            break;
        case REDUCT_OPCODE_LAYOUT_NONE:
            fprintf(out, "%-6s %-6s %-6s", "", "", "");
            break;
        default:
            fprintf(out, "R%-5u R%-5u %c%-5u", a, b, isConst ? 'K' : 'R', c);
            break;
        }

        bool hasInlineConst = false;
        if (op == REDUCT_OPCODE_CLOSURE || isConst)
        {
            hasInlineConst = true;
        }

        bool isJump = (op == REDUCT_OPCODE_JMP || op == REDUCT_OPCODE_JMPF || op == REDUCT_OPCODE_JMPT);
        if (isJump)
        {
            int target = (int)i + 1 + sax;
            fprintf(out, " ; -> [%04u]\n", target);
        }
        else if (hasInlineConst && c < slotCount)
        {
            fprintf(out, " ; ");
            reduct_dump_print_const(function, (uint16_t)c, out);
            fprintf(out, "\n");
        }
        else
        {
            fprintf(out, "\n");
        }
    }

    if (slotCount > 0)
    {
        fprintf(out, "--------------------------------------------------------------------------------\n");
        for (uint16_t i = 0; i < slotCount; ++i)
        {
            fprintf(out, "[K%03u] ", (unsigned int)i);
            reduct_dump_print_const(function, i, out);
            fprintf(out, "\n");
        }
    }

    fprintf(out, "================================================================================\n");

    for (uint16_t i = 0; i < function->constantCount; ++i)
    {
        reduct_handle_t handle = function->constants[i];
        if (REDUCT_HANDLE_IS_FUNCTION(handle))
        {
            reduct_dump_internal(reduct, REDUCT_HANDLE_TO_FUNCTION(handle), out);
        }
    }
}

REDUCT_API void reduct_dump_function(reduct_t* reduct, reduct_handle_t function, FILE* out)
{
    assert(reduct != NULL);
    assert(out != NULL);

    if (!REDUCT_HANDLE_IS_FUNCTION(function))
    {
        return;
    }

    reduct_dump_internal(reduct, REDUCT_HANDLE_TO_FUNCTION(function), out);
}

static void reduct_dump_escape_gv_record(const char* str, size_t len, FILE* out)
{
    for (size_t i = 0; i < len; i++)
    {
        char c = str[i];
        if (c == '<' || c == '>' || c == '|' || c == '{' || c == '}' || c == '"' || c == '\\')
        {
            fprintf(out, "\\%c", c);
        }
        else
        {
            fputc(c, out);
        }
    }
}

static void reduct_dump_gv_print_handle(reduct_handle_t handle, FILE* out)
{
    if (REDUCT_HANDLE_IS_NUMBER(handle))
    {
        char text[REDUCT_NUMBER_MAX_LENGTH + 1];
        reduct_number_format(text, sizeof(text), REDUCT_HANDLE_TO_NUMBER(handle));
        fputs(text, out);
    }
    else if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = REDUCT_HANDLE_TO_STRING(handle);
        if (string->flags & REDUCT_STRING_FLAG_QUOTED)
        {
            fprintf(out, "\\\"");
            reduct_dump_escape_gv_record(string->chars, string->length, out);
            fprintf(out, "\\\"");
        }
        else
        {
            reduct_dump_escape_gv_record(string->chars, string->length, out);
        }
    }
    else if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        fprintf(out, "(");
        for (uint32_t i = 0; i < list->length; ++i)
        {
            reduct_dump_gv_print_handle(list->handles[i], out);
            if (i < list->length - 1)
            {
                fprintf(out, " ");
            }
        }
        fprintf(out, ")");
    }
    else if (REDUCT_HANDLE_IS_FUNCTION(handle))
    {
        fprintf(out, "(function %p)", (void*)REDUCT_HANDLE_TO_FUNCTION(handle));
    }
    else
    {
        fprintf(out, "(%s)", REDUCT_HANDLE_GET_TYPE_STRING(handle));
    }
}

static const char* reduct_dump_node_color(reduct_rvsdg_node_type_t type)
{
    switch (type)
    {
    case REDUCT_RVSDG_NODE_TYPE_SIMPLE_OPCODE:
    case REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST:
        return "#FFFF82";
    case REDUCT_RVSDG_NODE_TYPE_GAMMA:
        return "#80FF80";
    case REDUCT_RVSDG_NODE_TYPE_LAMBDA:
        return "#80B3FF";
    case REDUCT_RVSDG_NODE_TYPE_PHI:
        return "#FFB380";
    default:
        return "#ffffff";
    }
}

static void reduct_dump_gv_node(reduct_t* reduct, reduct_rvsdg_node_t* node, FILE* out)
{
    bool isStructural = node->regionCount > 0;

    const reduct_rvsdg_node_info_t* info = reduct_rvsdg_node_get_info(node->type);
    const char* fillcolor = reduct_dump_node_color(node->type);

    if (isStructural)
    {
        const char* label = info->name;

        fprintf(out, "  subgraph cluster_node_%p {\n", (void*)node);
        fprintf(out, "    label=\"%s\";\n", label);
        fprintf(out, "    style=filled; fillcolor=\"%s\"; color=black;\n", fillcolor);

        if (node->inputCount > 0)
        {
            fprintf(out, "    node_%p_in [shape=record, style=filled, fillcolor=\"#ffffff\", label=\"", (void*)node);
            for (uint16_t i = 0; i < node->inputCount; i++)
            {
                if (i > 0)
                    fprintf(out, "|");
                fprintf(out, "<in_%u> in %u", i, i);
            }
            fprintf(out, "\"];\n");
        }

        reduct_rvsdg_region_t* region = node->firstRegion;
        for (uint16_t i = 0; i < node->regionCount && region != NULL; i++, region = region->next)
        {
            fprintf(out, "    subgraph cluster_region_%p {\n", (void*)region);
            fprintf(out, "      label=\"Region %u\";\n      style=filled; fillcolor=\"#fafafa\"; color=gray;\n", i);

            if (region->argumentCount > 0)
            {
                fprintf(out, "      region_%p_args [shape=record, style=filled, fillcolor=\"#eeeeee\", label=\"",
                    (void*)region);
                for (uint16_t j = 0; j < region->argumentCount; j++)
                {
                    if (j > 0)
                        fprintf(out, "|");
                    fprintf(out, "<arg_%u> arg %u", j, j);
                }
                fprintf(out, "\"];\n");
            }

            for (reduct_rvsdg_node_t* child = region->firstNode; child != NULL; child = child->next)
            {
                reduct_dump_gv_node(reduct, child, out);
            }

            fprintf(out,
                "      region_%p_res [shape=record, style=filled, fillcolor=\"#eeeeee\", label=\"<res> res\"];\n",
                (void*)region);
            fprintf(out, "    }\n");
        }

        fprintf(out, "    node_%p_out [shape=record, style=filled, fillcolor=\"#ffffff\", label=\"<out> out\"];\n",
            (void*)node);

        if (node->inputCount > 0 && node->firstRegion != NULL && node->firstRegion->argumentCount > 0)
        {
            fprintf(out, "    node_%p_in -> region_%p_args [style=invis];\n", (void*)node, (void*)node->firstRegion);
        }

        region = node->firstRegion;
        while (region != NULL && region->next != NULL)
        {
            if (region->next->argumentCount > 0)
            {
                fprintf(out, "    region_%p_res -> region_%p_args [style=invis];\n", (void*)region,
                    (void*)region->next);
            }
            region = region->next;
        }

        reduct_rvsdg_region_t* last = node->firstRegion;
        if (last != NULL)
        {
            while (last->next != NULL)
                last = last->next;
            fprintf(out, "    region_%p_res -> node_%p_out [style=invis];\n", (void*)last, (void*)node);
        }

        fprintf(out, "  }\n");
    }
    else
    {
        fprintf(out, "  node_%p [style=filled, fillcolor=\"%s\", label=\"", (void*)node, fillcolor);

        if (node->inputCount > 0 || node->output != NULL)
        {
            fprintf(out, "{");
        }

        if (node->inputCount > 0)
        {
            fprintf(out, "{");
            for (uint16_t i = 0; i < node->inputCount; i++)
            {
                if (i > 0)
                    fprintf(out, "|");
                fprintf(out, "<in_%u> in %u", i, i);
            }
            fprintf(out, "} | ");
        }

        if (reduct_rvsdg_node_is_opcode(node))
        {
            fprintf(out, "OP: %s", REDUCT_OPCODE_GET_NAME(node->opcode));
        }
        else if (reduct_rvsdg_node_is_constant(node))
        {
            fprintf(out, "CONST: ");
            reduct_dump_gv_print_handle(node->constant, out);
        }
        else
        {
            fprintf(out, "INVALID");
        }

        if (node->output != NULL)
        {
            fprintf(out, " | {<out> out}");
        }
        if (node->inputCount > 0 || node->output != NULL)
        {
            fprintf(out, "}");
        }
        fprintf(out, "\"];\n");
    }
}

static void reduct_dump_gv_user(FILE* out, reduct_rvsdg_user_t* user)
{
    if (reduct_rvsdg_user_is_result(user))
    {
        fprintf(out, "region_%p_res:res", (void*)reduct_rvsdg_user_region(user));
        return;
    }

    reduct_rvsdg_node_t* node = reduct_rvsdg_user_node(user);
    if (node->regionCount > 0)
    {
        fprintf(out, "node_%p_in:in_%u", (void*)node, user->index);
    }
    else
    {
        fprintf(out, "node_%p:in_%u", (void*)node, user->index);
    }
}

static void reduct_dump_gv_edges(reduct_rvsdg_node_t** nodes, size_t count, FILE* out)
{
    for (size_t n = 0; n < count; n++)
    {
        reduct_rvsdg_node_t* node = nodes[n];

        for (reduct_rvsdg_edge_t* edge = node->output->firstEdge; edge != NULL; edge = edge->next)
        {
            if (node->regionCount > 0)
            {
                fprintf(out, "  node_%p_out:out -> ", (void*)node);
            }
            else
            {
                fprintf(out, "  node_%p:out -> ", (void*)node);
            }

            reduct_dump_gv_user(out, edge->user);
            fprintf(out, ";\n");
        }

        for (reduct_rvsdg_region_t* region = node->firstRegion; region != NULL; region = region->next)
        {
            for (reduct_rvsdg_origin_t* arg = region->firstArgument; arg != NULL; arg = arg->next)
            {
                for (reduct_rvsdg_edge_t* edge = arg->firstEdge; edge != NULL; edge = edge->next)
                {
                    fprintf(out, "  region_%p_args:arg_%u -> ", (void*)region, arg->index);
                    reduct_dump_gv_user(out, edge->user);
                    fprintf(out, ";\n");
                }
            }
        }
    }
}

static void reduct_dump_collect_nodes(reduct_t* reduct, reduct_rvsdg_node_t* node, reduct_rvsdg_node_t*** nodes,
    size_t* count, size_t* capacity)
{
    for (size_t i = 0; i < *count; i++)
    {
        if ((*nodes)[i] == node)
        {
            return;
        }
    }

    if (*count >= *capacity)
    {
        *capacity = (*capacity == 0) ? 16 : *capacity * 2;
        REDUCT_SCRATCH_GROW(reduct, *nodes, reduct_rvsdg_node_t*, *capacity);
    }
    (*nodes)[(*count)++] = node;

    for (reduct_rvsdg_user_t* input = node->firstInput; input != NULL; input = input->next)
    {
        reduct_rvsdg_node_t* producer = reduct_rvsdg_origin_node(reduct_rvsdg_user_origin(input));
        if (producer != NULL)
        {
            reduct_dump_collect_nodes(reduct, producer, nodes, count, capacity);
        }
    }

    for (reduct_rvsdg_region_t* region = node->firstRegion; region != NULL; region = region->next)
    {
        for (reduct_rvsdg_node_t* child = region->firstNode; child != NULL; child = child->next)
        {
            reduct_dump_collect_nodes(reduct, child, nodes, count, capacity);
        }

        reduct_rvsdg_node_t* producer = reduct_rvsdg_origin_node(reduct_rvsdg_user_origin(region->result));
        if (producer != NULL)
        {
            reduct_dump_collect_nodes(reduct, producer, nodes, count, capacity);
        }
    }
}

REDUCT_API void reduct_dump_rvsdg(reduct_t* reduct, reduct_handle_t graph, FILE* out)
{
    assert(reduct != NULL);
    assert(out != NULL);

    reduct_rvsdg_node_t* root = REDUCT_HANDLE_TO_RVSDG_NODE(graph);

    size_t capacity = 16;
    size_t nodeCount = 0;
    REDUCT_SCRATCH_GET(reduct, nodes, reduct_rvsdg_node_t*, capacity);

    reduct_dump_collect_nodes(reduct, root, &nodes, &nodeCount, &capacity);

    fprintf(out, "digraph RVSDG {\n");
    fprintf(out, "  node [shape=record, fontname=\"Courier\"];\n");
    fprintf(out, "  edge [fontname=\"Courier\"];\n");
    fprintf(out, "  rankdir=TB;\n");
    fprintf(out, "  compound=true;\n");
    fprintf(out, "  label=\"RVSDG Graph: %p\";\n", (void*)REDUCT_HANDLE_TO_RVSDG_NODE(graph));

    for (size_t n = 0; n < nodeCount; n++)
    {
        if (nodes[n]->region == NULL)
        {
            reduct_dump_gv_node(reduct, nodes[n], out);
        }
    }

    reduct_dump_gv_edges(nodes, nodeCount, out);

    fprintf(out, "}\n");

    REDUCT_SCRATCH_PUT(reduct, nodes);
}