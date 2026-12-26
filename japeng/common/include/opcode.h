#ifndef OPCODE_H
#define OPCODE_H

#include <stdint.h>

typedef enum {
    OP_CONSTANT,
    OP_GET_LOCAL,
    OP_SET_LOCAL,
    OP_GET_GLOBAL,
    OP_SET_GLOBAL,
    OP_GET_FIELD,
    OP_SET_FIELD,
    OP_GET_STATIC,
    OP_SET_STATIC,
    OP_JUMP,
    OP_JUMP_IF_FALSE,
    OP_LOOP,
    OP_SEND,
    OP_INVOKE_VIRTUAL,
    OP_IMPL_SEND,
    OP_SUPER_CALL,
    OP_STATIC_CALL,
    OP_CALL,
    OP_POP,
    OP_DUP,
    OP_RETURN,
    OP_NEW_INSTANCE,
    OP_CLOSURE,
    OP_GET_UPVALUE,
    OP_SET_UPVALUE,
    OP_CONCAT,
    OP_ADD_INT,
    OP_SUB_INT,
    OP_MUL_INT,
    OP_DIV_INT,
    OP_REM_INT,
    OP_ADD_FLOAT,
    OP_SUB_FLOAT,
    OP_MUL_FLOAT,
    OP_DIV_FLOAT,
    OP_ADD_DEC,
    OP_SUB_DEC,
    OP_MUL_DEC,
    OP_DIV_DEC,
    OP_LESS,
    OP_GREAT,
    OP_EQUAL,
    OP_NEQUAL,
    OP_NGREAT,
    OP_NLESS,
    OP_EQUAL_INT,
    OP_NEQUAL_INT,
    OP_LESS_INT,
    OP_GREAT_INT,
    OP_NLESS_INT,
    OP_NGREAT_INT,
    OP_EQUAL_FLOAT,
    OP_NEQUAL_FLOAT,
    OP_LESS_FLOAT,
    OP_GREAT_FLOAT,
    OP_NLESS_FLOAT,
    OP_NGREAT_FLOAT,
    OP_SHL,
    OP_SHR,
    OP_BAND,
    OP_BOR,
    OP_BXOR,
    OP_BNOT,
    OP_NOT,
    OP_INDEX_GET,
    OP_INDEX_SET,
    OP_BUILD_LIST,
    OP_POP_JUMP_IF_FALSE,
    OP_GET_SELF_FIELD,
    OP_IINC,
    OP_MAX
} Opcode;

/* 命令を作成する */
static inline uint32_t make_inst(Opcode op, uint32_t operand) {
    return ((uint32_t)op << 24) | (operand & 0x00FFFFFF);
}

static inline uint32_t make_call_operand(uint8_t arg_count, uint16_t index) {
    return ((uint32_t)arg_count << 16) | (index & 0xFFFF);
}

static inline uint32_t make_send_inst(uint8_t arg_count, uint16_t msg_index) {
    return make_inst(OP_SEND, make_call_operand(arg_count, msg_index));
}

static inline uint32_t make_virtual_call_inst(uint8_t arg_count, uint16_t vtable_index) {
    return make_inst(OP_INVOKE_VIRTUAL, make_call_operand(arg_count, vtable_index));
}

static inline uint32_t make_super_call_inst(uint8_t arg_count, uint16_t fn_index) {
    return make_inst(OP_SUPER_CALL, make_call_operand(arg_count, fn_index));
}

static inline uint32_t make_iinc_operand(uint16_t slot, int8_t delta) {
    return ((uint32_t)(uint8_t)delta << 16) | (slot & 0xFFFF);
}

static inline int8_t get_iinc_delta(uint32_t inst) {
    return (int8_t)((inst >> 16) & 0xFF);
}

static inline uint16_t get_iinc_slot(uint32_t inst) {
    return (uint16_t)(inst & 0xFFFF);
}

/* 命令を取り出す */
static inline Opcode get_op(uint32_t instruction) {
    return (Opcode)(instruction >> 24);
}

static inline uint32_t get_operand(uint32_t instruction) {
    return (instruction & 0x00FFFFFF);
}

static inline uint8_t get_send_args(uint32_t instruction) {
    return ((uint8_t)(instruction >> 16) & 0xFF);
}

static inline uint16_t get_send_index(uint32_t instruction) {
    return ((uint16_t)instruction & 0xFFFF);
}
#endif
