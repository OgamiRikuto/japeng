#include "ast.h"
#include "object.h"
#include "preprocessor.h"
#include <stdio.h>

typedef struct YYLTYPE {
    int first_line;
    int first_column;
    int last_line;
    int last_column;
} YYLTYPE;

extern YYLTYPE yylloc;
extern int yylineno;
extern const char* current_filename;
extern Location current_ast_loc;

static ASTNode* alloc_node(ASTNodeType kind)
{
    ASTNode* node = (ASTNode*)malloc(sizeof(ASTNode));
    if(node == NULL) {
        fprintf(stderr, "[Fatal Error] Out of memory during AST construction.\n");
        exit(EXIT_FAILURE);
    }

    node->kind = kind;
    node->is_parenthesized = false;
    node->loc = current_ast_loc;
    node->loc.filename = current_filename ? current_filename : "unknown.je";

    return node;
}

ASTNode* create_stmt_node(ASTNode* left, ASTNode* right)
{
    ASTNode* node = alloc_node(AST_STMT);
    node->stmt.left = left;
    node->stmt.right = right;
    return node;
}

ASTNode* create_class_node(ASTNode* name, ASTNode* type)
{
    ASTNode* node = alloc_node(AST_CLASS);
    node->klass.classname = name;
    node->klass.types = type;
    return node;
}

ASTNode* create_func_type_node(ASTNode* params, ASTNode* rets)
{
    ASTNode* node = alloc_node(AST_FUNC_TYPE);
    node->func_type.params = params;
    node->func_type.rets = rets;
    return node;
}

ASTNode* create_literal_node(LiteralKind kind, Symbol* raw)
{
    ASTNode* node = alloc_node(AST_LITERAL);
    node->literal.kind = kind;
    node->literal.raw = raw;
    return node;
}

ASTNode* create_identifier_node(Symbol* name)
{
    ASTNode* node = alloc_node(AST_IDENTIFIER);
    node->identifier.name = name;
    return node;
}

ASTNode* create_send_node(ASTNode* receiver, ASTNode* message, ASTNode* args)
{
    ASTNode* node = alloc_node(AST_SEND);
    node->send.receiver = receiver;
    node->send.message = message;
    node->send.args = args;
    node->send.type_args = NULL;
    return node;
}

ASTNode* create_block_node(ASTNode* args, ASTNode* rets, ASTNode* body)
{
    ASTNode* node = alloc_node(AST_BLOCK);
    node->block.args = args;
    node->block.rets = rets;
    node->block.body = body;
    node->block.has_ret = rets != NULL;
    return node;
}

ASTNode* create_vardecl_node(ASTNode* identifier, ASTNode* type)
{
    ASTNode* node = alloc_node(AST_VAR_DECL);
    node->var_decl.is_static = false;
    node->var_decl.identifier = identifier;
    node->var_decl.type = type;
    node->var_decl.default_val = NULL;
    node->var_decl.type_params = NULL;
    return node;
}

ASTNode* create_classdef_node(bool is_interface, ASTNode* class, ASTNode* super, ASTNode* from, ASTNode* interfaces, ASTNode* members)
{
    ASTNode* node = alloc_node(AST_CLASS_DEF);
    node->class_def.is_interface = is_interface;
    node->class_def.klass = class;
    node->class_def.super_class = super;
    node->class_def.from_classes = from;
    node->class_def.interfaces = interfaces;
    node->class_def.members = members;
    return node;
}

ASTNode* create_fielddecl_node(bool is_static, ASTNode* identifier, ASTNode* type, ASTNode* from, ASTNode* default_data)
{
    ASTNode* node = alloc_node(AST_FIELD_DECL);
    node->field_decl.is_static = is_static;
    node->field_decl.identifier = identifier;
    node->field_decl.type = type;
    node->field_decl.from_class = from;
    node->field_decl.default_data = default_data;
    return node;
}

ASTNode* create_return_node(ASTNode* expr)
{
    ASTNode* node = alloc_node(AST_RETURN);
    node->ret.expr = expr;
    return node;
}

ASTNode* create_break_node()
{
    return alloc_node(AST_BREAK);
}

ASTNode* create_continue_node()
{
    return alloc_node(AST_CONTINUE);
}

ASTNode* create_index_access_node(ASTNode* target, ASTNode* index)
{
    ASTNode* node = alloc_node(AST_INDEX_ACCESS);
    node->index_access.target = target;
    node->index_access.index = index;
    return node;
}

ASTNode* create_construct_node(ASTNode* class_node, ASTNode* args)
{
    ASTNode* node = alloc_node(AST_CONSTRUCT);
    node->construct.class_node = class_node;
    node->construct.args = args;
    return node;
}

ASTNode* create_import_node(Symbol* path, ASTNode* name, ASTNode* alias)
{
    ASTNode* node = alloc_node(AST_IMPORT);
    node->import_stmt.path = path;
    node->import_stmt.name = name;
    node->import_stmt.alias = alias;
    return node;
}

ASTNode* create_list_literal_node(ASTNode* elements)
{
    ASTNode* node = alloc_node(AST_LIST_LITERAL);
    node->list_literal.elements = elements;
    return node;
}

ASTNode* create_unary_node(Symbol* op, ASTNode* operand) 
{
    ASTNode* node = alloc_node(AST_UNARY);
    node->unary.op = op;
    node->unary.operand = operand;
    return node;
}

ASTNode* create_enumdef_node(ASTNode* name, bool is_native, EnumMember* members, int member_count) 
{
    ASTNode* node = alloc_node(AST_ENUM_DEF);
    node->enum_def.name         = name;
    node->enum_def.is_native    = is_native;
    node->enum_def.members      = members;
    node->enum_def.member_count = member_count;
    return node;
}
