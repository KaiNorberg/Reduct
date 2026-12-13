#ifndef REDUCT_RVSDG_H
#define REDUCT_RVSDG_H 1

#include <reduct/defs.h>
#include <reduct/inst.h>

#include <stdbool.h>
#include <stdio.h>

struct reduct;
struct reduct_rvsdg_origin;
struct reduct_rvsdg_user;
struct reduct_rvsdg_edge;

/**
 * @file rvsdg.h
 * @brief Intermediate Representation
 * @defgroup rvsdg RVSDG
 *
 * Reduct uses a IR (Intermediate representation) heavily inspired by the RVSDG (Regionalized Value State
 * Dependence Graph).
 *
 * ## Nodes, Regions and Edges
 *
 * A RVSDG representation is made up of nodes, regions and edges. Nodes represent operations (addition, subtraction,
 * branches, functions, etc.), regions represent computations (a sequence of nodes) and edges represent data
 * dependencies between nodes.
 *
 * Each node can have any number of inputs but will always have exactly one output. Each region can have any number of
 * arguments but will also always have exactly one result.
 *
 * ## Ports
 *
 * The ends of an edge are called ports. An edge always goes from an origin to a user. Origins are node outputs and
 * region arguments, users are node inputs and region results. Since both kinds of port are represented by the same
 * structures, every port records whether it belongs to a node or a region in its `ownerKind` field.
 *
 * @note Nodes having one output and regions having one result is a deviation from the paper, however, since Reduct is
 * immutable, we can know that any expression will always produce exactly one output/result, so the representation can
 * be simplified.
 *
 * ## Structure
 *
 * Included is a simple description of how data flows through the RVSDG:
 *
 * - A node takes in some number of inputs which get passed as arguments to the regions within the node (details depend
 * on node type, see below)
 * - A region contains some number of nodes which connect to its result and may connect to its arguments.
 * - The result of the regions within a node get passed as the output of the node (details depend on node type, see
 * below).
 * - The output of the node can then connect to other nodes or be returned as results of the parent region.
 *
 * ## Node Types
 *
 * A node can either be simple or structural, a simple node represents a primitive operation such as addition or
 * subtraction. Structural nodes contain regions and represent more complex logic such as function calls, loops or
 * conditionals.
 *
 * There are multiple types of structural node which defines how it passes data to and from the regions it might
 * contain. Included below is a list of all such types.
 *
 * @note Since Reduct is immutable and does not have traditional global variables, some node types, for example
 * delta nodes, will not be used. Omega nodes are also replaced with lambda nodes.
 *
 * ### Gamma Nodes
 *
 * A gamma node represents a branch or decision point. The first input to a gamma node is a predicate, if the output of
 * the predicate is truthy region 1 is executed, if it is falsy region 0 is executed. The remaining inputs are passed as
 * arguments to the corresponding region with that regions outputs mapped to the gamma nodes outputs.
 *
 * @note The paper describes a gamma node as taking in a selector instead of a predicate, this selector then outputs
 * the index of the region to execute. For simplicity, we will not be using this system.
 *
 * ### Lambda Nodes
 *
 * A lambda node represents a function and contains a single region representing a function's body. The inputs are not
 * the arguments to the lambda but instead captured variables. The single output is the function itself, not the result
 * of the function.
 *
 * @note The paper describes an "apply" node to represent a function invocation. For simplicity, this is represented as
 * simple `REDUCT_OPCODE_CALL` or `REDUCT_OPCODE_CALL_CONST` node.
 *
 * ### Phi Nodes
 *
 * A phi node allows a function to recursively call itself. It contains a single region containing a lambda
 * node, the output of the lambda node should be connected to the result of this region with the arguments
 * of this region connected to the inputs of the lambda node. The phi node itself only takes inputs for captured
 * variables and a outputs the lambda.
 *
 * @note The paper describes a phi node as being able to contain multiple lambda nodes for mutual recursion. This will
 * not be needed within Reduct.
 *
 * ## Region Arguments
 *
 * The arguments of a region are ordered as a number of leading non-captured arguments followed by one argument per
 * input of the owning node. Which arguments are non-captured depends on the node type.
 *
 * Its probably best to use the provided helpers such as `reduct_rvsdg_region_parameter_index` when possible due to
 * this.
 *
 * @see https://arxiv.org/abs/1912.05036 "RVSDG: An Intermediate Representation for Optimizing Compilers" (Nico
 * Reissmann et al., 2020)
 *
 * @{
 */

/**
 * @brief Owner of a data dependency origin or user.
 * @enum reduct_rvsdg_owner_kind_t
 */
typedef enum
{
    REDUCT_RVSDG_OWNER_NODE,   ///< The port belongs to a node (output/input).
    REDUCT_RVSDG_OWNER_REGION, ///< The port belongs to a region (argument/result).
} reduct_rvsdg_owner_kind_t;

/**
 * @brief Origin of a data dependency edge.
 *
 * An origin is either the output of a node or an argument of a region.
 *
 * @struct reduct_rvsdg_origin_t
 */
typedef struct reduct_rvsdg_origin
{
    reduct_rvsdg_owner_kind_t ownerKind; ///< The kind of owner (node or region).
    union {
        struct reduct_rvsdg_node* node;     ///< The node this origin belongs to.
        struct reduct_rvsdg_region* region; ///< The region this origin belongs to.
    };
    struct reduct_rvsdg_edge* firstEdge; ///< List of edges originating from this output/argument.
    struct reduct_rvsdg_origin* next;    ///< Next argument in the region's argument list, `NULL` for node outputs.
    struct reduct_rvsdg_origin* scratch; ///< Owned by the optimization pass currently running, see the invariants.
    uint16_t index;                      ///< The index for the associated output/argument.
    uint16_t edgeCount;                  ///< The number of edges originating from this output/argument.
} reduct_rvsdg_origin_t;

/**
 * @brief User of a data dependency edge.
 *
 * A user is either an input of a node or the result of a region.
 *
 * @struct reduct_rvsdg_user_t
 */
typedef struct reduct_rvsdg_user
{
    reduct_rvsdg_owner_kind_t ownerKind; ///< The kind of owner (node or region).
    union {
        struct reduct_rvsdg_node* node;     ///< The node this user belongs to.
        struct reduct_rvsdg_region* region; ///< The region this user belongs to.
    };
    uint16_t index;                 ///< The index for the associated input/result.
    struct reduct_rvsdg_edge* edge; ///< The single edge connecting to this input's/result's origin.
    struct reduct_rvsdg_user* next; ///< Next input in the node's input list, `NULL` for region results.
} reduct_rvsdg_user_t;

/**
 * @brief Edge structure representing a data dependency.
 * @struct reduct_rvsdg_edge_t
 */
typedef struct reduct_rvsdg_edge
{
    struct reduct_rvsdg_origin* origin; ///< The port the edge originates from.
    struct reduct_rvsdg_user* user;     ///< The port the edge ends at.
    struct reduct_rvsdg_edge* next;     ///< The next edge in the origin's edge list.
    struct reduct_rvsdg_edge* prev;     ///< The previous edge in the origin's edge list.
} reduct_rvsdg_edge_t;

/**
 * @brief Node type.
 */
typedef uint8_t reduct_rvsdg_node_type_t;
#define REDUCT_RVSDG_NODE_TYPE_INVALID 0       ///< Invalid node type.
#define REDUCT_RVSDG_NODE_TYPE_SIMPLE_OPCODE 1 ///< Represents a primitive operation (opcode).
#define REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST 2  ///< Represents a constant.
#define REDUCT_RVSDG_NODE_TYPE_GAMMA 3         ///< Represents a branch or decision point.
#define REDUCT_RVSDG_NODE_TYPE_LAMBDA 4        ///< Represents a function.
#define REDUCT_RVSDG_NODE_TYPE_PHI 5           ///< Represents a phi node.

/**
 * @brief Node flags.
 */
typedef uint8_t reduct_rvsdg_node_flags_t;
#define REDUCT_RVSDG_NODE_FLAGS_NONE 0                   ///< No flags.
#define REDUCT_RVSDG_NODE_FLAGS_LAMBDA_VARIADIC (1 << 0) ///< Lambda node is variadic.

/**
 * @brief Information about a node type.
 * @struct reduct_rvsdg_node_info_t
 */
typedef struct reduct_rvsdg_node_info
{
    const char* name;         ///< The name of the node type.
    uint16_t dataInputOffset; ///< The index of the first data input (inputs before it are control inputs).
} reduct_rvsdg_node_info_t;

/**
 * @brief Get information about a node type.
 *
 * @param type The node type.
 * @return Pointer to the node info structure, never `NULL`.
 */
REDUCT_API const reduct_rvsdg_node_info_t* reduct_rvsdg_node_get_info(reduct_rvsdg_node_type_t type);

/**
 * @brief A node in the RVSDG.
 * @struct reduct_rvsdg_node_t
 */
typedef struct reduct_rvsdg_node
{
    reduct_rvsdg_node_type_t type;   ///< The type of the node.
    reduct_rvsdg_node_flags_t flags; ///< Node flags, interpretation depends on node type.
    uint16_t inputCount;             ///< Number of input ports.
    uint16_t regionCount;            ///< Number of regions in the node.
    uint8_t _reserved[2];
    struct reduct_rvsdg_user* firstInput;    ///< List of input ports.
    struct reduct_rvsdg_origin* output;      ///< The output port.
    struct reduct_rvsdg_region* firstRegion; ///< List of regions in the node.
    struct reduct_rvsdg_region* region;      ///< The region this node belongs to, or `NULL`.
    struct reduct_rvsdg_node* next;          ///< Next node in the region's node list.
    union {
        reduct_opcode_t opcode;   ///< The opcode associated with the node.
        reduct_handle_t constant; ///< The constant value associated with the node.
    };
} reduct_rvsdg_node_t;

/**
 * @brief Represents a computation.
 * @struct reduct_rvsdg_region_t
 */
typedef struct reduct_rvsdg_region
{
    uint16_t argumentCount; ///< Number of arguments to the region.
    uint8_t _reserved[6];
    reduct_rvsdg_origin_t* firstArgument; ///< List of argument ports.
    reduct_rvsdg_user_t* result;          ///< The result port.
    struct reduct_rvsdg_node* firstNode;  ///< First node in the region.
    struct reduct_rvsdg_node* lastNode;   ///< Last node in the region.
    struct reduct_rvsdg_node* node;       ///< The node that owns this region, or `NULL`.
    struct reduct_rvsdg_region* next;     ///< Next region in the owning node's region list.
} reduct_rvsdg_region_t;

/**
 * @brief Get the item that contains an RVSDG node.
 *
 * @param _node Pointer to the node.
 * @return Pointer to the containing item.
 */
#define REDUCT_RVSDG_NODE_TO_ITEM(_node) REDUCT_CONTAINER_OF(_node, reduct_item_t, rvsdgNode)

/**
 * @brief Get the item that contains an RVSDG edge.
 *
 * @param _edge Pointer to the edge.
 * @return Pointer to the containing item.
 */
#define REDUCT_RVSDG_EDGE_TO_ITEM(_edge) REDUCT_CONTAINER_OF(_edge, reduct_item_t, rvsdgEdge)

/**
 * @brief Get the item that contains an RVSDG region.
 *
 * @param _region Pointer to the region.
 * @return Pointer to the containing item.
 */
#define REDUCT_RVSDG_REGION_TO_ITEM(_region) REDUCT_CONTAINER_OF(_region, reduct_item_t, rvsdgRegion)

/**
 * @brief Get the item that contains an RVSDG user port.
 *
 * @param _user Pointer to the user port.
 * @return Pointer to the containing item.
 */
#define REDUCT_RVSDG_USER_TO_ITEM(_user) REDUCT_CONTAINER_OF(_user, reduct_item_t, rvsdgUser)

/**
 * @brief Get the item that contains an RVSDG origin port.
 *
 * @param _origin Pointer to the origin port.
 * @return Pointer to the containing item.
 */
#define REDUCT_RVSDG_ORIGIN_TO_ITEM(_origin) REDUCT_CONTAINER_OF(_origin, reduct_item_t, rvsdgOrigin)

/**
 * @brief Get the region that contains a region.
 *
 * @param region The region.
 * @return The region containing the node that owns `region`, or `NULL` if `region` is the outermost region.
 */
static inline REDUCT_ALWAYS_INLINE reduct_rvsdg_region_t* reduct_rvsdg_region_parent(reduct_rvsdg_region_t* region)
{
    return region->node != NULL ? region->node->region : NULL;
}

/**
 * @brief Get the node that owns an origin port, if any.
 *
 * @param origin The origin port.
 * @return The owning node, or `NULL` if the origin is a region argument.
 */
static inline REDUCT_ALWAYS_INLINE reduct_rvsdg_node_t* reduct_rvsdg_origin_node(const reduct_rvsdg_origin_t* origin)
{
    return origin->ownerKind == REDUCT_RVSDG_OWNER_NODE ? origin->node : NULL;
}

/**
 * @brief Get the region an origin port is defined in.
 *
 * For a node output this is the region containing the node, for a region argument it is the region itself.
 *
 * @param origin The origin port.
 * @return The region the value is defined in.
 */
static inline REDUCT_ALWAYS_INLINE reduct_rvsdg_region_t* reduct_rvsdg_origin_region(
    const reduct_rvsdg_origin_t* origin)
{
    return origin->ownerKind == REDUCT_RVSDG_OWNER_NODE ? origin->node->region : origin->region;
}

/**
 * @brief Check if an origin is a region argument.
 *
 * @param origin The origin port.
 * @return true if the origin is an argument of a region.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_origin_is_argument(const reduct_rvsdg_origin_t* origin)
{
    return origin->ownerKind == REDUCT_RVSDG_OWNER_REGION;
}

/**
 * @brief Get the node that owns a user port, if any.
 *
 * @param user The user port.
 * @return The owning node, or `NULL` if the user is a region result.
 */
static inline REDUCT_ALWAYS_INLINE reduct_rvsdg_node_t* reduct_rvsdg_user_node(const reduct_rvsdg_user_t* user)
{
    return user->ownerKind == REDUCT_RVSDG_OWNER_NODE ? user->node : NULL;
}

/**
 * @brief Get the region a user port belongs to.
 *
 * For a node input this is the region containing the node, for a region result it is the region itself.
 *
 * @param user The user port.
 * @return The region the port belongs to.
 */
static inline REDUCT_ALWAYS_INLINE reduct_rvsdg_region_t* reduct_rvsdg_user_region(const reduct_rvsdg_user_t* user)
{
    return user->ownerKind == REDUCT_RVSDG_OWNER_NODE ? user->node->region : user->region;
}

/**
 * @brief Check if a user is a region result.
 *
 * @param user The user port.
 * @return true if the user is the result of a region.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_user_is_result(const reduct_rvsdg_user_t* user)
{
    return user->ownerKind == REDUCT_RVSDG_OWNER_REGION;
}

/**
 * @brief Get the origin connected to a port.
 *
 * @param user The user port.
 * @return The origin feeding the port, or `NULL` if the port is not connected.
 */
static inline REDUCT_ALWAYS_INLINE reduct_rvsdg_origin_t* reduct_rvsdg_user_origin(const reduct_rvsdg_user_t* user)
{
    return user->edge != NULL ? user->edge->origin : NULL;
}

/**
 * @brief Get the origin of an edge.
 *
 * @param edge The edge.
 * @return The port the edge originates from.
 */
static inline REDUCT_ALWAYS_INLINE reduct_rvsdg_origin_t* reduct_rvsdg_edge_origin(const reduct_rvsdg_edge_t* edge)
{
    return edge->origin;
}

/**
 * @brief Get the user of an edge.
 *
 * @param edge The edge.
 * @return The port the edge ends at.
 */
static inline REDUCT_ALWAYS_INLINE reduct_rvsdg_user_t* reduct_rvsdg_edge_user(const reduct_rvsdg_edge_t* edge)
{
    return edge->user;
}

/**
 * @brief Check if a node is a simple node.
 *
 * @param node The node.
 * @return true if the node is a simple opcode or constant node.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_node_is_simple(const reduct_rvsdg_node_t* node)
{
    return node->type == REDUCT_RVSDG_NODE_TYPE_SIMPLE_OPCODE || node->type == REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST;
}

/**
 * @brief Check if a node is a structural node.
 *
 * @param node The node.
 * @return true if the node contains regions.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_node_is_structural(const reduct_rvsdg_node_t* node)
{
    return node->type == REDUCT_RVSDG_NODE_TYPE_GAMMA || node->type == REDUCT_RVSDG_NODE_TYPE_LAMBDA ||
        node->type == REDUCT_RVSDG_NODE_TYPE_PHI;
}

/**
 * @brief Check if a node is a simple opcode node.
 *
 * @param node The node.
 * @return true if the node represents an opcode.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_node_is_opcode(const reduct_rvsdg_node_t* node)
{
    return node->type == REDUCT_RVSDG_NODE_TYPE_SIMPLE_OPCODE;
}

/**
 * @brief Check if a node is a constant node.
 *
 * @param node The node.
 * @return true if the node represents a constant.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_node_is_constant(const reduct_rvsdg_node_t* node)
{
    return node->type == REDUCT_RVSDG_NODE_TYPE_SIMPLE_CONST;
}

/**
 * @brief Check if a node performs a given opcode.
 *
 * @param node The node.
 * @param opcode The opcode to check for, any mode bits are ignored.
 * @return true if the node is a simple opcode node with that opcode.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_node_has_opcode(const reduct_rvsdg_node_t* node,
    reduct_opcode_t opcode)
{
    return node->type == REDUCT_RVSDG_NODE_TYPE_SIMPLE_OPCODE && node->opcode == REDUCT_OPCODE_BASE(opcode);
}

/**
 * @brief Check if a node is a gamma node.
 *
 * @param node The node.
 * @return true if the node represents a branch.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_node_is_gamma(const reduct_rvsdg_node_t* node)
{
    return node->type == REDUCT_RVSDG_NODE_TYPE_GAMMA;
}

/**
 * @brief Check if a node is a lambda node.
 *
 * @param node The node.
 * @return true if the node represents a function.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_node_is_lambda(const reduct_rvsdg_node_t* node)
{
    return node->type == REDUCT_RVSDG_NODE_TYPE_LAMBDA;
}

/**
 * @brief Check if a node is a phi node.
 *
 * @param node The node.
 * @return true if the node represents a recursive function.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_rvsdg_node_is_phi(const reduct_rvsdg_node_t* node)
{
    return node->type == REDUCT_RVSDG_NODE_TYPE_PHI;
}

/**
 * @brief Allocate a new IR node.
 *
 * The node is not added to a region, has no inputs, no regions and a type of `REDUCT_RVSDG_NODE_TYPE_INVALID`. It does
 * have an output port.
 *
 * @param reduct Pointer to the Reduct structure.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new(struct reduct* reduct);

/**
 * @brief Create a simple opcode node.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the node to, or `NULL`.
 * @param opcode The opcode to use.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_opcode(struct reduct* reduct,
    reduct_rvsdg_region_t* region, reduct_opcode_t opcode);

/**
 * @brief Create a simple constant node.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the node to, or `NULL`.
 * @param constant The constant to use.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_constant(struct reduct* reduct,
    reduct_rvsdg_region_t* region, reduct_handle_t constant);

/**
 * @brief Create a simple unary opcode node.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the node to, or `NULL`.
 * @param opcode The opcode to use.
 * @param input The origin of the input.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_unary(struct reduct* reduct, reduct_rvsdg_region_t* region,
    reduct_opcode_t opcode, reduct_rvsdg_origin_t* input);

/**
 * @brief Create a simple binary opcode node.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the node to, or `NULL`.
 * @param opcode The opcode to use.
 * @param left The origin of the left input.
 * @param right The origin of the right input.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_binary(struct reduct* reduct,
    reduct_rvsdg_region_t* region, reduct_opcode_t opcode, reduct_rvsdg_origin_t* left, reduct_rvsdg_origin_t* right);

/**
 * @brief Create a simple ternary opcode node.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the node to, or `NULL`.
 * @param opcode The opcode to use.
 * @param a The origin of the first input.
 * @param b The origin of the second input.
 * @param c The origin of the third input.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_simple_ternary(struct reduct* reduct,
    reduct_rvsdg_region_t* region, reduct_opcode_t opcode, reduct_rvsdg_origin_t* a, reduct_rvsdg_origin_t* b,
    reduct_rvsdg_origin_t* c);

/**
 * @brief Create a lambda node.
 *
 * The node is created with a single region.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the node to, or `NULL`.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_lambda(struct reduct* reduct, reduct_rvsdg_region_t* region);

/**
 * @brief Create a phi node.
 *
 * The node is created with a single region.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the node to, or `NULL`.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_phi(struct reduct* reduct, reduct_rvsdg_region_t* region);

/**
 * @brief Create a gamma node.
 *
 * The node is created with one predicate input and two regions.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the node to, or `NULL`.
 * @return The newly allocated node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_gamma(struct reduct* reduct, reduct_rvsdg_region_t* region);

/**
 * @brief Create a `REDUCT_OPCODE_CALL` node and connect a callable to its first input.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the call node to, or `NULL`.
 * @param callable The origin representing the function to call.
 * @return The newly created call node.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_new_call(struct reduct* reduct, reduct_rvsdg_region_t* region,
    reduct_rvsdg_origin_t* callable);

/**
 * @brief Add a new input port to a node.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param node The node to add the input to.
 * @return The newly created user port.
 */
REDUCT_API reduct_rvsdg_user_t* reduct_rvsdg_node_add_input(struct reduct* reduct, reduct_rvsdg_node_t* node);

/**
 * @brief Add a new input port to a node and connect an origin to it.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param node The node to add the input to.
 * @param origin The origin to connect to the new input.
 * @return The newly created user port.
 */
REDUCT_API reduct_rvsdg_user_t* reduct_rvsdg_node_connect_input(struct reduct* reduct, reduct_rvsdg_node_t* node,
    reduct_rvsdg_origin_t* origin);

/**
 * @brief Remove an input port from a node.
 *
 * @param user The user port to remove.
 * @return true if the port was removed, false if it does not belong to a node.
 */
REDUCT_API bool reduct_rvsdg_node_remove_input(reduct_rvsdg_user_t* user);

/**
 * @brief Add a new region to a node.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param node The node to add the region to.
 * @return The newly created region.
 */
REDUCT_API reduct_rvsdg_region_t* reduct_rvsdg_node_add_region(struct reduct* reduct, reduct_rvsdg_node_t* node);

/**
 * @brief Add a new argument port to a region.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The region to add the argument to.
 * @return The newly created origin port.
 */
REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_region_add_argument(struct reduct* reduct,
    reduct_rvsdg_region_t* region);

/**
 * @brief Remove an argument port from a region.
 *
 * @param origin The origin port to remove.
 * @return true if the argument was removed, false if it is still in use or does not belong to a region.
 */
REDUCT_API bool reduct_rvsdg_region_remove_argument(reduct_rvsdg_origin_t* origin);

/**
 * @brief Add a node to a region.
 *
 * @param region Pointer to the region to add the node to.
 * @param node Pointer to the node to add.
 */
REDUCT_API void reduct_rvsdg_region_add_node(reduct_rvsdg_region_t* region, reduct_rvsdg_node_t* node);

/**
 * @brief Remove a node from its region.
 *
 * @param node Pointer to the node to remove.
 */
REDUCT_API void reduct_rvsdg_region_remove_node(reduct_rvsdg_node_t* node);

/**
 * @brief Get an input port of a node by index.
 *
 * @param node The node to search.
 * @param index The index of the input port.
 * @return The user port, or `NULL` if the node has no input with that index.
 */
REDUCT_API reduct_rvsdg_user_t* reduct_rvsdg_node_input(reduct_rvsdg_node_t* node, uint16_t index);

/**
 * @brief Get the origin connected to an input port of a node.
 *
 * @param node The node to search.
 * @param index The index of the input port.
 * @return The origin port, or `NULL` if there is no such input or it is not connected.
 */
REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_node_input_origin(reduct_rvsdg_node_t* node, uint16_t index);

/**
 * @brief Get the node whose output is connected to an input port of a node.
 *
 * @note This does not resolve region arguments, so it returns `NULL` when the input is fed by a region argument. Use
 * `reduct_rvsdg_node_input_source_node` to follow region arguments to the value they alias.
 *
 * @param node The node to search.
 * @param index The index of the input port.
 * @return The producing node, or `NULL` if there is none.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_input_node(reduct_rvsdg_node_t* node, uint16_t index);

/**
 * @brief Get the origin an input port of a node ultimately reads from.
 *
 * Region arguments are followed to the value they alias, see `reduct_rvsdg_origin_resolve`.
 *
 * @param node The node to search.
 * @param index The index of the input port.
 * @return The resolved origin, or `NULL` if there is no such input or it is not connected.
 */
REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_node_input_source(reduct_rvsdg_node_t* node, uint16_t index);

/**
 * @brief Get the node an input port of a node ultimately reads from.
 *
 * Region arguments are followed to the value they alias, see `reduct_rvsdg_origin_resolve`.
 *
 * @param node The node to search.
 * @param index The index of the input port.
 * @return The producing node, or `NULL` if there is none.
 */
REDUCT_API reduct_rvsdg_node_t* reduct_rvsdg_node_input_source_node(reduct_rvsdg_node_t* node, uint16_t index);

/**
 * @brief Get the constant connected to an input port of a node.
 *
 * @param node The node to search.
 * @param index The index of the input port.
 * @param outConstant Pointer to store the constant in, only written when the function returns true.
 * @return true if the input is connected to a constant node.
 */
REDUCT_API bool reduct_rvsdg_node_input_constant(reduct_rvsdg_node_t* node, uint16_t index,
    reduct_handle_t* outConstant);

/**
 * @brief Get the constant an origin represents.
 *
 * @param origin The origin to inspect, can be `NULL`.
 * @param outConstant Pointer to store the constant in, only written when the function returns true.
 * @return true if the origin is the output of a constant node.
 */
REDUCT_API bool reduct_rvsdg_origin_constant(reduct_rvsdg_origin_t* origin, reduct_handle_t* outConstant);

/**
 * @brief Get an argument port of a region by index.
 *
 * @param region The region to search.
 * @param index The index of the argument port.
 * @return The origin port, or `NULL` if the region has no argument with that index.
 */
REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_region_argument(reduct_rvsdg_region_t* region, uint16_t index);

/**
 * @brief Get the number of captured values a region receives from its owning node.
 *
 * @param region The region.
 * @return The number of arguments bound to an input of the owning node. A gamma region returns zero, since its
 * arguments bind directly to its inputs, and so does a region with no owning node.
 */
REDUCT_API uint16_t reduct_rvsdg_region_capture_count(reduct_rvsdg_region_t* region);

/**
 * @brief Get the number of parameters a region declares.
 *
 * Only lambda regions have parameters, all other regions return zero.
 *
 * @param region The region.
 * @return The number of parameters of the region.
 */
REDUCT_API uint16_t reduct_rvsdg_region_parameter_count(reduct_rvsdg_region_t* region);

/**
 * @brief Map an argument index to the index of the parameter it declares.
 *
 * @param region The region.
 * @param argIndex The index of the argument.
 * @param outParameterIndex Pointer to store the parameter index in, only written when the function returns true.
 * @return true if the argument is a parameter of the owning lambda.
 */
REDUCT_API bool reduct_rvsdg_region_parameter_index(reduct_rvsdg_region_t* region, uint16_t argIndex,
    uint16_t* outParameterIndex);

/**
 * @brief Map an argument index to the index of the captured value it receives.
 *
 * @param region The region.
 * @param argIndex The index of the argument.
 * @param outCaptureIndex Pointer to store the capture index in, only written when the function returns true.
 * @return true if the argument receives a captured value from the owning node.
 */
REDUCT_API bool reduct_rvsdg_region_capture_index(reduct_rvsdg_region_t* region, uint16_t argIndex,
    uint16_t* outCaptureIndex);

/**
 * @brief Check if an argument is the recursion slot of a phi region.
 *
 * @param region The region.
 * @param argIndex The index of the argument.
 * @return true if the argument is the slot a phi node uses to refer to the result of the recursive call.
 */
REDUCT_API bool reduct_rvsdg_region_is_recur_argument(reduct_rvsdg_region_t* region, uint16_t argIndex);

/**
 * @brief Get the number of parameters of a lambda node.
 *
 * @param lambda The lambda node.
 * @return The number of parameters, or zero if the node is not a lambda.
 */
REDUCT_API uint16_t reduct_rvsdg_node_lambda_arity(reduct_rvsdg_node_t* lambda);

/**
 * @brief Get the region a gamma node executes for a predicate value.
 *
 * @param gamma The gamma node.
 * @param truthy Whether to get the region executed for a truthy predicate rather than a falsy one.
 * @return The region, or `NULL` if the node is not a gamma node.
 */
REDUCT_API reduct_rvsdg_region_t* reduct_rvsdg_node_gamma_region(reduct_rvsdg_node_t* gamma, bool truthy);

/**
 * @brief Map a node input index to the region argument index it feeds.
 *
 * @param node The owning node.
 * @param region The target region, must belong to `node`.
 * @param inputIndex The index of the input on the node.
 * @param outArgIndex Pointer to store the mapped argument index in, only written when the function returns true.
 * @return true if the input is passed to the region as an argument.
 */
REDUCT_API bool reduct_rvsdg_node_input_to_argument(reduct_rvsdg_node_t* node, reduct_rvsdg_region_t* region,
    uint16_t inputIndex, uint16_t* outArgIndex);

/**
 * @brief Map a region argument index to the node input index it receives.
 *
 * Useful since the index of an argument and the index of the input it receives need not be equal, for example, a gamma
 * node uses its first input for the predicate and a lambda node has one argument per parameter in addition to one per
 * input.
 *
 * @param region The region containing the argument.
 * @param argIndex The index of the argument within the region.
 * @param outInputIndex Pointer to store the mapped input index in, only written when the function returns true.
 * @return true if the argument receives a value from an input of the owning node.
 */
REDUCT_API bool reduct_rvsdg_region_argument_to_input(reduct_rvsdg_region_t* region, uint16_t argIndex,
    uint16_t* outInputIndex);

/**
 * @brief Check if a region is an ancestor of another, or if they are the same.
 *
 * @param region The region to start from.
 * @param ancestor The potential ancestor region.
 * @return true if `ancestor` is an ancestor of (or the same as) `region`.
 */
REDUCT_API bool reduct_rvsdg_region_is_ancestor_or_same(reduct_rvsdg_region_t* region, reduct_rvsdg_region_t* ancestor);

/**
 * @brief Check if an origin is the recursion slot of a phi node.
 *
 * @param node The phi node.
 * @param origin The origin to check.
 * @return true if the origin is the slot a phi node uses to refer to the result of the recursive call.
 */
REDUCT_API bool reduct_rvsdg_node_is_recur_origin(reduct_rvsdg_node_t* node, reduct_rvsdg_origin_t* origin);

/**
 * @brief Check if a node is contained in the region of a phi node.
 *
 * @param node The node to check.
 * @return true if the node is a direct member of a phi node's region. Nodes deeper inside, such as the body of a
 * lambda the region contains, return false.
 */
REDUCT_API bool reduct_rvsdg_node_is_inside_phi(reduct_rvsdg_node_t* node);

/**
 * @brief Resolve an origin to the value it aliases.
 *
 * @param origin The starting origin to resolve, can be `NULL`.
 * @return The origin reached by following aliasing region arguments to the values they stand for. The walk stops at a
 * value that is not a region argument and at a phi region argument, which refers to the result of the recursive call.
 */
REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_origin_resolve(reduct_rvsdg_origin_t* origin);

/**
 * @brief Wrap a lambda node in a phi node for recursive calls.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param lambda The lambda node to wrap.
 */
REDUCT_API void reduct_rvsdg_node_phi_wrap_lambda(struct reduct* reduct, reduct_rvsdg_node_t* lambda);

/**
 * @brief Lift an origin from an outer region to an inner region, creating a new argument in the inner region and
 * connecting it to the outer origin.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param region The inner region to lift the origin into.
 * @param outerValue The origin in the outer region to lift.
 * @return The origin in the inner region representing the lifted value, which is `outerValue` itself when the region
 * has no owning node.
 */
REDUCT_API reduct_rvsdg_origin_t* reduct_rvsdg_region_lift_origin(struct reduct* reduct, reduct_rvsdg_region_t* region,
    reduct_rvsdg_origin_t* outerValue);

/**
 * @brief Connects an origin to a user via an edge.
 *
 * @warning The user must not already be connected.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param origin Pointer to the origin port.
 * @param user Pointer to the user port.
 */
REDUCT_API void reduct_rvsdg_edge_connect(struct reduct* reduct, reduct_rvsdg_origin_t* origin,
    reduct_rvsdg_user_t* user);

/**
 * @brief Disconnect an edge from its origin and user.
 *
 * @param edge Pointer to the edge to disconnect, can be `NULL`.
 */
REDUCT_API void reduct_rvsdg_edge_disconnect(reduct_rvsdg_edge_t* edge);

/**
 * @brief Redirect an existing edge from its current origin to a new origin.
 *
 * @param edge The edge to redirect.
 * @param newOrigin The new origin to connect the edge to.
 */
REDUCT_API void reduct_rvsdg_edge_redirect(reduct_rvsdg_edge_t* edge, reduct_rvsdg_origin_t* newOrigin);

/**
 * @brief Redirect all users of an origin to a new origin.
 *
 * @param origin The current origin.
 * @param newOrigin The new origin to redirect users to.
 */
REDUCT_API void reduct_rvsdg_origin_redirect_users(reduct_rvsdg_origin_t* origin, reduct_rvsdg_origin_t* newOrigin);

/**
 * @brief Removes a node from its region and disconnects it from all of its edges.
 *
 * Nodes that are only used by `node` are deleted as well, recursively.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param node Pointer to the node to delete.
 */
REDUCT_API void reduct_rvsdg_node_delete(struct reduct* reduct, reduct_rvsdg_node_t* node);

/**
 * @brief Check if two nodes are structurally identical.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param nodeA First node.
 * @param nodeB Second node.
 * @return true if the nodes are identical, false otherwise.
 */
REDUCT_API bool reduct_rvsdg_node_is_identical(struct reduct* reduct, reduct_rvsdg_node_t* nodeA,
    reduct_rvsdg_node_t* nodeB);

/**
 * @brief Clear the scratch pointer of every origin in a region and its sub-regions.
 *
 * @param region The region to clear, can be `NULL`.
 */
REDUCT_API void reduct_rvsdg_region_clear_scratch(reduct_rvsdg_region_t* region);

/** @} */

#endif
