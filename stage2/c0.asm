# Stage 2: c0 (Minimal C-subset Compiler written in asm0)
# Compiled by asm0.bin -> c0.bin
# Reads MiniC-0 source on stdin, emits BootCPU-32 asm0 assembly on stdout.
#
# Supported MiniC-0 language:
#   - Types: int, char, void, char*, int*, global int[N], global char[N]
#   - Statements: { ... }, local decls (with optional init), if/else, while, return, expr;
#   - Expressions: dec/hex/char/str literals, vars, arrays, calls, =, ||, &&, |, ^, &,
#                  ==, !=, <, <=, >, >=, <<, >>, +, -, *, /, %, unary -/!/&
#   - Comments: // ... and /* ... */
#   - Builtins: getc(), putc(c), puterr(c), exit(code)
#
# Memory layout:
#   0x10000 .. 0x4FFFF : input C source buffer (NUL-terminated)
#   0x50000 .. 0x5FFFF : GSYMS (40B/entry: ty[4], size[4], name[32])
#   0x60000 .. 0x63FFF : LSYMS (40B/entry: ty[4], off[4], name[32])
#   0x64000 .. 0x7FFFF : STRPOOL (raw escaped string bytes, NUL-terminated)
#   0x80000 .. 0x83FFF : STROFFS (4B pointer per string id)
#   0x84000 .. 0x843FF : TOKSTR (current identifier/token text)
#
# Calling convention emitted by c0:
#   - Args pushed left-to-right; param k of n is at [fp + 8 + (n-1-k)*4]
#   - Callee saves lr ([fp+4]) and fp ([fp+0]), allocates fixed 256B local frame
#   - Locals at [fp - 4], [fp - 8], ...
#   - Return value in r1; caller cleans n*4 bytes after call

# ======================== ENTRYPOINT ========================
:start
  # Read stdin into 0x10000
  li32 r2, 0x10000
:rd_loop
  getc r1
  blt r1, r0, rd_done
  stb r1, r2, 0
  addi r2, r2, 1
  jmp rd_loop
:rd_done
  stb r0, r2, 0

  # Init compiler state
  li32 r1, 0x10000
  la r2, v_src
  stw r1, r2, 0
  li32 r1, 0x64000
  la r2, v_sptr
  stw r1, r2, 0

  # Emit assembly preamble & runtime builtins
  la r1, s_preamble
  call emit_str

  # Prime lexer
  call next_tok

  # Parse all top-level declarations until EOF
:top_loop
  la r2, v_tok
  ldw r1, r2, 0
  beq r1, r0, top_done
  call parse_top
  jmp top_loop

:top_done
  # Emit string literals pool
  call emit_strings
  # Emit global variables / arrays
  call emit_globals
  halt r0

# ======================== LOW-LEVEL I/O & STRINGS ========================

# emit_str(r1=str)
:emit_str
  ldb r2, r1, 0
  beq r2, r0, es_done
  putc r2
  addi r1, r1, 1
  jmp emit_str
:es_done
  ret

# emit_ch(r1=ch)
:emit_ch
  putc r1
  ret

# emit_int(r1=signed_int)
:emit_int
  addi r15, r15, -24
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  mov r5, r1
  blt r5, r0, ei_neg
  bne r5, r0, ei_pos
  ldi r1, 48
  putc r1
  jmp ei_ret
:ei_neg
  ldi r1, 45
  putc r1
  sub r5, r0, r5
:ei_pos
  addi r6, r15, 12       # digit stack at r15+12..r15+23 (12 bytes)
  ldi r3, 0              # count
  ldi r4, 10
:ei_div
  beq r5, r0, ei_out
  mod r2, r5, r4
  div r5, r5, r4
  addi r2, r2, 48
  add r1, r6, r3
  stb r2, r1, 0
  addi r3, r3, 1
  jmp ei_div
:ei_out
  beq r3, r0, ei_ret
  addi r3, r3, -1
  add r1, r6, r3
  ldb r2, r1, 0
  putc r2
  jmp ei_out
:ei_ret
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  addi r15, r15, 24
  ret

# emit_lbl_ref(r1=id): prints "__L<id>"
:emit_lbl_ref
  addi r15, r15, -8
  stw r14, r15, 0
  stw r5, r15, 4
  mov r5, r1
  la r1, s_lbl_pfx
  call emit_str
  mov r1, r5
  call emit_int
  ldw r14, r15, 0
  ldw r5, r15, 4
  addi r15, r15, 8
  ret

# emit_lbl_def(r1=id): prints ":__L<id>\n"
:emit_lbl_def
  addi r15, r15, -8
  stw r14, r15, 0
  stw r5, r15, 4
  mov r5, r1
  ldi r1, 58             # ':'
  putc r1
  mov r1, r5
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  ldw r14, r15, 0
  ldw r5, r15, 4
  addi r15, r15, 8
  ret

# new_lbl -> r1
:new_lbl
  la r2, v_lbl
  ldw r1, r2, 0
  addi r3, r1, 1
  stw r3, r2, 0
  ret

# streq(r1, r2) -> r1 (1/0)
:streq
  ldb r3, r1, 0
  ldb r4, r2, 0
  bne r3, r4, sq_no
  beq r3, r0, sq_yes
  addi r1, r1, 1
  addi r2, r2, 1
  jmp streq
:sq_yes
  ldi r1, 1
  ret
:sq_no
  ldi r1, 0
  ret

# strcpy(r1=dst, r2=src)
:strcpy
  ldb r3, r2, 0
  stb r3, r1, 0
  beq r3, r0, sc_done
  addi r1, r1, 1
  addi r2, r2, 1
  jmp strcpy
:sc_done
  ret

# die(r1=msg): prints msg + '\n' to stderr and halts 1
:die
  ldb r2, r1, 0
  beq r2, r0, die_end
  puterr r2
  addi r1, r1, 1
  jmp die
:die_end
  ldi r1, 10
  puterr r1
  ldi r1, 1
  halt r1

# ======================== LEXER ========================

# is_ident_char(r1=ch) -> r1 (1/0)
:is_ident
  ldi r2, 95             # '_'
  beq r1, r2, ii_yes
  ldi r2, 48             # '0'
  blt r1, r2, ii_no
  ldi r2, 58             # '9'+1
  blt r1, r2, ii_yes
  ldi r2, 65             # 'A'
  blt r1, r2, ii_no
  ldi r2, 91             # 'Z'+1
  blt r1, r2, ii_yes
  ldi r2, 97             # 'a'
  blt r1, r2, ii_no
  ldi r2, 123            # 'z'+1
  blt r1, r2, ii_yes
:ii_no
  ldi r1, 0
  ret
:ii_yes
  ldi r1, 1
  ret

# next_tok: advances v_src and sets v_tok, v_val, TOKSTR
:next_tok
  addi r15, r15, -16
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  stw r7, r15, 12

  la r2, v_src
  ldw r5, r2, 0          # r5 = src ptr

:lx_skip
  ldb r1, r5, 0
  beq r1, r0, lx_eof
  ldi r2, 33
  blt r1, r2, lx_ws      # <= 32
  # Check // and /* comments
  ldi r2, 47             # '/'
  bne r1, r2, lx_tok
  ldb r3, r5, 1
  beq r3, r2, lx_linecmt
  ldi r2, 42             # '*'
  beq r3, r2, lx_blkcmt
  jmp lx_tok
:lx_ws
  addi r5, r5, 1
  jmp lx_skip
:lx_linecmt
  addi r5, r5, 2
:lx_lc_loop
  ldb r1, r5, 0
  beq r1, r0, lx_eof
  addi r5, r5, 1
  ldi r2, 10
  bne r1, r2, lx_lc_loop
  jmp lx_skip
:lx_blkcmt
  addi r5, r5, 2
:lx_bc_loop
  ldb r1, r5, 0
  beq r1, r0, lx_eof
  addi r5, r5, 1
  ldi r2, 42             # '*'
  bne r1, r2, lx_bc_loop
  ldb r1, r5, 0
  ldi r2, 47             # '/'
  bne r1, r2, lx_bc_loop
  addi r5, r5, 1
  jmp lx_skip

:lx_eof
  la r2, v_src
  stw r5, r2, 0
  la r2, v_tok
  stw r0, r2, 0
  jmp lx_ret

:lx_tok
  # Check digit ('0'..'9')
  ldi r2, 48
  blt r1, r2, lx_notnum
  ldi r2, 58
  blt r1, r2, lx_num
:lx_notnum
  # Check char literal '\''
  ldi r2, 39
  beq r1, r2, lx_char
  # Check string literal '"'
  ldi r2, 34
  beq r1, r2, lx_str
  # Check ident start (A-Z, a-z, _)
  call is_ident
  bne r1, r0, lx_ident

  # Operators (2-char then 1-char)
  ldb r1, r5, 0
  ldb r2, r5, 1
  addi r5, r5, 1

  # ==
  ldi r3, 61
  bne r1, r3, lx_o1
  bne r2, r3, lx_1ch
  addi r5, r5, 1
  ldi r1, 20
  jmp lx_settok
:lx_o1
  # !=
  ldi r3, 33
  bne r1, r3, lx_o2
  ldi r3, 61
  bne r2, r3, lx_1ch
  addi r5, r5, 1
  ldi r1, 21
  jmp lx_settok
:lx_o2
  # <= or <<
  ldi r3, 60
  bne r1, r3, lx_o3
  ldi r3, 61
  beq r2, r3, lx_le
  ldi r3, 60
  bne r2, r3, lx_1ch
  addi r5, r5, 1
  ldi r1, 26             # <<
  jmp lx_settok
:lx_le
  addi r5, r5, 1
  ldi r1, 22             # <=
  jmp lx_settok
:lx_o3
  # >= or >>
  ldi r3, 62
  bne r1, r3, lx_o4
  ldi r3, 61
  beq r2, r3, lx_ge
  ldi r3, 62
  bne r2, r3, lx_1ch
  addi r5, r5, 1
  ldi r1, 27             # >>
  jmp lx_settok
:lx_ge
  addi r5, r5, 1
  ldi r1, 23             # >=
  jmp lx_settok
:lx_o4
  # &&
  ldi r3, 38
  bne r1, r3, lx_o5
  bne r2, r3, lx_1ch
  addi r5, r5, 1
  ldi r1, 24             # &&
  jmp lx_settok
:lx_o5
  # ||
  ldi r3, 124
  bne r1, r3, lx_1ch
  bne r2, r3, lx_1ch
  addi r5, r5, 1
  ldi r1, 25             # ||
  jmp lx_settok
:lx_1ch
  # r1 already holds ASCII char
:lx_settok
  la r2, v_src
  stw r5, r2, 0
  la r2, v_tok
  stw r1, r2, 0
  jmp lx_ret

# Number literal (decimal or 0x hex)
:lx_num
  ldi r6, 0              # acc
  ldb r1, r5, 0
  ldi r2, 48             # '0'
  bne r1, r2, lx_dec
  ldb r1, r5, 1
  ldi r2, 120            # 'x'
  beq r1, r2, lx_hex
  ldi r2, 88             # 'X'
  bne r1, r2, lx_dec
:lx_hex
  addi r5, r5, 2
:lx_hl
  ldb r1, r5, 0
  ldi r2, 48
  blt r1, r2, lx_ndone
  ldi r2, 58
  blt r1, r2, lx_hd
  ldi r2, 65
  blt r1, r2, lx_ndone
  ldi r2, 71
  blt r1, r2, lx_hu
  ldi r2, 97
  blt r1, r2, lx_ndone
  ldi r2, 103
  blt r1, r2, lx_hlo
  jmp lx_ndone
:lx_hd
  addi r1, r1, -48
  jmp lx_ha
:lx_hu
  addi r1, r1, -55
  jmp lx_ha
:lx_hlo
  addi r1, r1, -87
:lx_ha
  shli r6, r6, 4
  or r6, r6, r1
  addi r5, r5, 1
  jmp lx_hl

:lx_dec
  ldi r7, 10
:lx_dl
  ldb r1, r5, 0
  ldi r2, 48
  blt r1, r2, lx_ndone
  ldi r2, 58
  blt r1, r2, lx_da
  jmp lx_ndone
:lx_da
  addi r1, r1, -48
  mul r6, r6, r7
  add r6, r6, r1
  addi r5, r5, 1
  jmp lx_dl
:lx_ndone
  la r2, v_val
  stw r6, r2, 0
  ldi r1, 2              # TOK_NUM
  jmp lx_settok

# Char literal
:lx_char
  addi r5, r5, 1         # skip opening '\''
  ldb r1, r5, 0
  addi r5, r5, 1
  ldi r2, 92             # '\\'
  bne r1, r2, lx_cdone
  ldb r1, r5, 0
  addi r5, r5, 1
  ldi r2, 110            # 'n'
  bne r1, r2, lx_cr
  ldi r1, 10
  jmp lx_cdone
:lx_cr
  ldi r2, 114            # 'r'
  bne r1, r2, lx_ct
  ldi r1, 13
  jmp lx_cdone
:lx_ct
  ldi r2, 116            # 't'
  bne r1, r2, lx_c0
  ldi r1, 9
  jmp lx_cdone
:lx_c0
  ldi r2, 48             # '0'
  bne r1, r2, lx_cdone
  ldi r1, 0
:lx_cdone
  addi r5, r5, 1         # skip closing '\''
  la r2, v_val
  stw r1, r2, 0
  ldi r1, 2              # TOK_NUM
  jmp lx_settok

# String literal -> copy raw text (including escapes) into STRPOOL, record id
:lx_str
  addi r5, r5, 1         # skip opening '"'
  la r2, v_scnt
  ldw r6, r2, 0          # r6 = str id
  addi r3, r6, 1
  stw r3, r2, 0
  la r2, v_sptr
  ldw r7, r2, 0          # r7 = pool write ptr
  # Store STROFFS[id] = r7
  li32 r3, 0x80000
  shli r4, r6, 2
  add r3, r3, r4
  stw r7, r3, 0
:lx_sloop
  ldb r1, r5, 0
  beq r1, r0, lx_sdone
  addi r5, r5, 1
  ldi r2, 34             # '"'
  beq r1, r2, lx_sdone
  stb r1, r7, 0
  addi r7, r7, 1
  ldi r2, 92             # '\\' -> copy escaped char verbatim for asm0 .str
  bne r1, r2, lx_sloop
  ldb r1, r5, 0
  beq r1, r0, lx_sdone
  addi r5, r5, 1
  stb r1, r7, 0
  addi r7, r7, 1
  jmp lx_sloop
:lx_sdone
  stb r0, r7, 0
  addi r7, r7, 1
  la r2, v_sptr
  stw r7, r2, 0
  la r2, v_val
  stw r6, r2, 0
  ldi r1, 3              # TOK_STR
  jmp lx_settok

# Identifier or keyword
:lx_ident
  li32 r6, 0x84000       # TOKSTR
:lx_il
  ldb r1, r5, 0
  call is_ident
  beq r1, r0, lx_idone
  ldb r1, r5, 0
  stb r1, r6, 0
  addi r5, r5, 1
  addi r6, r6, 1
  jmp lx_il
:lx_idone
  stb r0, r6, 0
  # Check keywords
  li32 r1, 0x84000
  la r2, kw_int
  call streq
  bne r1, r0, lx_kint
  li32 r1, 0x84000
  la r2, kw_char
  call streq
  bne r1, r0, lx_kchar
  li32 r1, 0x84000
  la r2, kw_void
  call streq
  bne r1, r0, lx_kvoid
  li32 r1, 0x84000
  la r2, kw_if
  call streq
  bne r1, r0, lx_kif
  li32 r1, 0x84000
  la r2, kw_else
  call streq
  bne r1, r0, lx_kelse
  li32 r1, 0x84000
  la r2, kw_while
  call streq
  bne r1, r0, lx_kwhile
  li32 r1, 0x84000
  la r2, kw_return
  call streq
  bne r1, r0, lx_kret
  ldi r1, 1              # TOK_IDENT
  jmp lx_settok
:lx_kint
  ldi r1, 10
  jmp lx_settok
:lx_kchar
  ldi r1, 11
  jmp lx_settok
:lx_kvoid
  ldi r1, 12
  jmp lx_settok
:lx_kif
  ldi r1, 13
  jmp lx_settok
:lx_kelse
  ldi r1, 14
  jmp lx_settok
:lx_kwhile
  ldi r1, 15
  jmp lx_settok
:lx_kret
  ldi r1, 16
  jmp lx_settok

:lx_ret
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  ldw r7, r15, 12
  addi r15, r15, 16
  ret

# expect(r1=tok): checks v_tok == r1, then calls next_tok
:expect
  addi r15, r15, -4
  stw r14, r15, 0
  la r2, v_tok
  ldw r3, r2, 0
  beq r1, r3, exp_ok
  la r1, s_err_syn
  call die
:exp_ok
  call next_tok
  ldw r14, r15, 0
  addi r15, r15, 4
  ret

# ======================== SYMBOL TABLES ========================

# add_global(r1=name, r2=ty, r3=size_bytes)
:add_global
  addi r15, r15, -12
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  mov r5, r1             # name
  la r4, v_gcnt
  ldw r6, r4, 0
  addi r1, r6, 1
  stw r1, r4, 0
  ldi r1, 40
  mul r6, r6, r1
  li32 r1, 0x50000
  add r6, r6, r1         # entry ptr
  stw r2, r6, 0          # ty
  stw r3, r6, 4          # size
  addi r1, r6, 8
  mov r2, r5
  call strcpy
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  addi r15, r15, 12
  ret

# find_global(r1=name) -> r1=entry ptr or 0
:find_global
  addi r15, r15, -16
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  stw r7, r15, 12
  mov r5, r1
  li32 r6, 0x50000
  la r2, v_gcnt
  ldw r7, r2, 0
:fg_loop
  beq r7, r0, fg_no
  mov r1, r5
  addi r2, r6, 8
  call streq
  bne r1, r0, fg_yes
  addi r6, r6, 40
  addi r7, r7, -1
  jmp fg_loop
:fg_yes
  mov r1, r6
  jmp fg_ret
:fg_no
  ldi r1, 0
:fg_ret
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  ldw r7, r15, 12
  addi r15, r15, 16
  ret

# add_local(r1=name, r2=ty, r3=fp_offset)
:add_local
  addi r15, r15, -12
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  mov r5, r1
  la r4, v_lcnt
  ldw r6, r4, 0
  addi r1, r6, 1
  stw r1, r4, 0
  ldi r1, 40
  mul r6, r6, r1
  li32 r1, 0x60000
  add r6, r6, r1
  stw r2, r6, 0          # ty
  stw r3, r6, 4          # fp_offset
  addi r1, r6, 8
  mov r2, r5
  call strcpy
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  addi r15, r15, 12
  ret

# find_local(r1=name) -> r1=entry ptr or 0 (searches reverse for shadowing)
:find_local
  addi r15, r15, -16
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  stw r7, r15, 12
  mov r5, r1
  la r2, v_lcnt
  ldw r7, r2, 0
:fl_loop
  beq r7, r0, fl_no
  addi r7, r7, -1
  ldi r1, 40
  mul r6, r7, r1
  li32 r1, 0x60000
  add r6, r6, r1
  mov r1, r5
  addi r2, r6, 8
  call streq
  bne r1, r0, fl_yes
  jmp fl_loop
:fl_yes
  mov r1, r6
  jmp fl_ret
:fl_no
  ldi r1, 0
:fl_ret
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  ldw r7, r15, 12
  addi r15, r15, 16
  ret

# ======================== TYPE PARSER ========================

# parse_type -> r1: 0=int/char/void, 1=char*, 2=int*
:parse_type
  addi r15, r15, -8
  stw r14, r15, 0
  stw r5, r15, 4
  la r2, v_tok
  ldw r5, r2, 0          # 10=int, 11=char, 12=void
  call next_tok
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 42             # '*'
  bne r1, r2, pt_scalar
  call next_tok
  ldi r2, 11             # char*
  beq r5, r2, pt_cptr
  ldi r1, 2              # int*
  jmp pt_ret
:pt_cptr
  ldi r1, 1              # char*
  jmp pt_ret
:pt_scalar
  # Remember base char vs int in high bit? No: return 11 if char, 0 if int/void
  ldi r2, 11
  beq r5, r2, pt_char
  ldi r1, 0
  jmp pt_ret
:pt_char
  ldi r1, 11             # marker for 'char' (distinguishes char[] from int[])
:pt_ret
  ldw r14, r15, 0
  ldw r5, r15, 4
  addi r15, r15, 8
  ret

# ======================== TOP-LEVEL PARSER ========================

:parse_top
  addi r15, r15, -48
  stw r14, r15, 0
  stw r5, r15, 4         # ty
  stw r6, r15, 8         # param count
  stw r7, r15, 12
  # [r15+16 .. r15+47] = saved name (32B)

  call parse_type
  mov r5, r1
  # Copy identifier name
  addi r1, r15, 16
  li32 r2, 0x84000
  call strcpy
  call next_tok

  # Check '(' (function) vs '[' (global array) vs ';' (global scalar)
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 40             # '('
  beq r1, r2, top_func
  ldi r2, 91             # '['
  beq r1, r2, top_arr

  # Global scalar (ty: if 11 -> 0, else ty)
  ldi r2, 11
  bne r5, r2, top_gs1
  ldi r5, 0
:top_gs1
  addi r1, r15, 16
  mov r2, r5
  ldi r3, 4
  call add_global
  ldi r1, 59             # ';'
  call expect
  jmp top_ret

:top_arr
  call next_tok          # consume '['
  la r2, v_val
  ldw r6, r2, 0          # array length
  ldi r1, 2
  call expect            # NUM
  ldi r1, 93
  call expect            # ']'
  ldi r1, 59
  call expect            # ';'
  ldi r2, 11
  beq r5, r2, top_carr
  # int array: ty=4, size=len*4
  shli r3, r6, 2
  addi r1, r15, 16
  ldi r2, 4
  call add_global
  jmp top_ret
:top_carr
  # char array: ty=3, size=len
  addi r1, r15, 16
  ldi r2, 3
  mov r3, r6
  call add_global
  jmp top_ret

:top_func
  call next_tok          # consume '('
  # Reset local symbol table
  la r2, v_lcnt
  stw r0, r2, 0
  la r2, v_lslot
  stw r0, r2, 0
  ldi r6, 0              # param count

  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 41             # ')'
  beq r1, r2, tf_p_done
:tf_ploop
  call parse_type
  mov r7, r1
  ldi r2, 11
  bne r7, r2, tf_ptok
  ldi r7, 0
:tf_ptok
  # Add param temporarily with offset = param_idx (fixed up after count known)
  li32 r1, 0x84000
  mov r2, r7
  mov r3, r6
  call add_local
  addi r6, r6, 1
  call next_tok          # consume param name
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 44             # ','
  bne r1, r2, tf_p_done
  call next_tok
  jmp tf_ploop

:tf_p_done
  ldi r1, 41             # ')'
  call expect

  # Forward declaration? (ends with ';')
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 59             # ';'
  bne r1, r2, tf_body
  call next_tok
  jmp top_ret

:tf_body
  # Fix up parameter offsets: param k -> 8 + (n - 1 - k) * 4
  ldi r7, 0
:tf_fix
  beq r7, r6, tf_fixdone
  ldi r1, 40
  mul r2, r7, r1
  li32 r1, 0x60000
  add r2, r2, r1         # entry ptr
  sub r3, r6, r7
  addi r3, r3, -1
  shli r3, r3, 2
  addi r3, r3, 8
  stw r3, r2, 4
  addi r7, r7, 1
  jmp tf_fix

:tf_fixdone
  # Allocate epilogue label
  call new_lbl
  la r2, v_epilogue
  stw r1, r2, 0

  # Emit ":f_<name>\n" + prologue
  la r1, s_fn_pfx
  call emit_str
  addi r1, r15, 16
  call emit_str
  la r1, s_fn_pro
  call emit_str

  # Parse function body block
  call parse_block

  # Emit epilogue label & return sequence
  la r2, v_epilogue
  ldw r1, r2, 0
  call emit_lbl_def
  la r1, s_fn_epi
  call emit_str

:top_ret
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  ldw r7, r15, 12
  addi r15, r15, 48
  ret

# ======================== STATEMENT PARSER ========================

:parse_block
  addi r15, r15, -4
  stw r14, r15, 0
  ldi r1, 123            # '{'
  call expect
:pb_loop
  la r2, v_tok
  ldw r1, r2, 0
  beq r1, r0, pb_end
  ldi r2, 125            # '}'
  beq r1, r2, pb_end
  call parse_stmt
  jmp pb_loop
:pb_end
  ldi r1, 125
  call expect
  ldw r14, r15, 0
  addi r15, r15, 4
  ret

:parse_stmt
  addi r15, r15, -20
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  stw r7, r15, 12
  stw r8, r15, 16

  la r2, v_tok
  ldw r1, r2, 0

  # '{' block
  ldi r2, 123
  bne r1, r2, st_chk_decl
  call parse_block
  jmp st_ret

:st_chk_decl
  # Local declaration: int / char
  ldi r2, 10
  beq r1, r2, st_decl
  ldi r2, 11
  bne r1, r2, st_chk_if

:st_decl
  call parse_type
  mov r5, r1
  ldi r2, 11
  bne r5, r2, st_d1
  ldi r5, 0
:st_d1
  # Allocate local slot: v_lslot += 1; off = -4 * v_lslot
  la r2, v_lslot
  ldw r6, r2, 0
  addi r6, r6, 1
  stw r6, r2, 0
  shli r7, r6, 2
  sub r7, r0, r7         # r7 = -4 * slot
  li32 r1, 0x84000
  mov r2, r5
  mov r3, r7
  call add_local
  call next_tok          # consume var name
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 61             # '=' optional initializer
  bne r1, r2, st_dsemi
  call next_tok
  call parse_expr
  # Emit "  stw r1, r13, <off>\n"
  la r1, s_stw_fp
  call emit_str
  mov r1, r7
  call emit_int
  ldi r1, 10
  putc r1
:st_dsemi
  ldi r1, 59
  call expect
  jmp st_ret

:st_chk_if
  ldi r2, 13             # 'if'
  bne r1, r2, st_chk_while
  call next_tok
  ldi r1, 40             # '('
  call expect
  call parse_expr
  ldi r1, 41             # ')'
  call expect
  call new_lbl
  mov r5, r1             # r5 = L_else
  la r1, s_beq_r1_0
  call emit_str
  mov r1, r5
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  call parse_stmt
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 14             # 'else'
  bne r1, r2, st_if_noelse
  call next_tok
  call new_lbl
  mov r6, r1             # r6 = L_end
  la r1, s_jmp
  call emit_str
  mov r1, r6
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  mov r1, r5
  call emit_lbl_def
  call parse_stmt
  mov r1, r6
  call emit_lbl_def
  jmp st_ret
:st_if_noelse
  mov r1, r5
  call emit_lbl_def
  jmp st_ret

:st_chk_while
  ldi r2, 15             # 'while'
  bne r1, r2, st_chk_ret
  call next_tok
  call new_lbl
  mov r5, r1             # L_cond
  call new_lbl
  mov r6, r1             # L_end
  mov r1, r5
  call emit_lbl_def
  ldi r1, 40
  call expect
  call parse_expr
  ldi r1, 41
  call expect
  la r1, s_beq_r1_0
  call emit_str
  mov r1, r6
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  call parse_stmt
  la r1, s_jmp
  call emit_str
  mov r1, r5
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  mov r1, r6
  call emit_lbl_def
  jmp st_ret

:st_chk_ret
  ldi r2, 16             # 'return'
  bne r1, r2, st_expr
  call next_tok
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 59             # ';'
  beq r1, r2, st_ret_void
  call parse_expr
:st_ret_void
  ldi r1, 59
  call expect
  la r1, s_jmp
  call emit_str
  la r2, v_epilogue
  ldw r1, r2, 0
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  jmp st_ret

:st_expr
  # Empty statement ';'
  ldi r2, 59
  beq r1, r2, st_empty
  call parse_expr
:st_empty
  ldi r1, 59
  call expect

:st_ret
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  ldw r7, r15, 12
  ldw r8, r15, 16
  addi r15, r15, 20
  ret

# ======================== EXPRESSION PARSER ========================

:parse_expr
  jmp parse_logor

# || (short-circuit)
:parse_logor
  addi r15, r15, -12
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  call parse_logand
:lo_loop
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 25             # '||'
  bne r1, r2, lo_done
  call next_tok
  call new_lbl
  mov r5, r1             # L_true
  call new_lbl
  mov r6, r1             # L_end
  la r1, s_bne_r1_0
  call emit_str
  mov r1, r5
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  call parse_logand
  la r1, s_bne_r1_0
  call emit_str
  mov r1, r5
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  la r1, s_ldi_r1_0
  call emit_str
  la r1, s_jmp
  call emit_str
  mov r1, r6
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  mov r1, r5
  call emit_lbl_def
  la r1, s_ldi_r1_1
  call emit_str
  mov r1, r6
  call emit_lbl_def
  jmp lo_loop
:lo_done
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  addi r15, r15, 12
  ret

# && (short-circuit)
:parse_logand
  addi r15, r15, -12
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  call parse_bitor
:la_loop
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 24             # '&&'
  bne r1, r2, la_done
  call next_tok
  call new_lbl
  mov r5, r1             # L_false
  call new_lbl
  mov r6, r1             # L_end
  la r1, s_beq_r1_0
  call emit_str
  mov r1, r5
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  call parse_bitor
  la r1, s_beq_r1_0
  call emit_str
  mov r1, r5
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  la r1, s_ldi_r1_1
  call emit_str
  la r1, s_jmp
  call emit_str
  mov r1, r6
  call emit_lbl_ref
  ldi r1, 10
  putc r1
  mov r1, r5
  call emit_lbl_def
  la r1, s_ldi_r1_0
  call emit_str
  mov r1, r6
  call emit_lbl_def
  jmp la_loop
:la_done
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  addi r15, r15, 12
  ret

# Bitwise |
:parse_bitor
  addi r15, r15, -4
  stw r14, r15, 0
  call parse_bitxor
:bor_loop
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 124            # '|'
  bne r1, r2, bor_done
  call next_tok
  la r1, s_push_r1
  call emit_str
  call parse_bitxor
  la r1, s_pop_r2
  call emit_str
  la r1, s_op_or
  call emit_str
  jmp bor_loop
:bor_done
  ldw r14, r15, 0
  addi r15, r15, 4
  ret

# Bitwise ^
:parse_bitxor
  addi r15, r15, -4
  stw r14, r15, 0
  call parse_bitand
:bx_loop
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 94             # '^'
  bne r1, r2, bx_done
  call next_tok
  la r1, s_push_r1
  call emit_str
  call parse_bitand
  la r1, s_pop_r2
  call emit_str
  la r1, s_op_xor
  call emit_str
  jmp bx_loop
:bx_done
  ldw r14, r15, 0
  addi r15, r15, 4
  ret

# Bitwise &
:parse_bitand
  addi r15, r15, -4
  stw r14, r15, 0
  call parse_eq
:ba_loop
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 38             # '&'
  bne r1, r2, ba_done
  call next_tok
  la r1, s_push_r1
  call emit_str
  call parse_eq
  la r1, s_pop_r2
  call emit_str
  la r1, s_op_and
  call emit_str
  jmp ba_loop
:ba_done
  ldw r14, r15, 0
  addi r15, r15, 4
  ret

# == and !=
:parse_eq
  addi r15, r15, -8
  stw r14, r15, 0
  stw r5, r15, 4
  call parse_rel
:eq_loop
  la r2, v_tok
  ldw r5, r2, 0
  ldi r2, 20             # ==
  beq r5, r2, eq_do
  ldi r2, 21             # !=
  bne r5, r2, eq_done
:eq_do
  call next_tok
  la r1, s_push_r1
  call emit_str
  call parse_rel
  la r1, s_pop_r2
  call emit_str
  ldi r2, 20
  beq r5, r2, eq_eq
  la r1, s_op_ne
  call emit_str
  jmp eq_loop
:eq_eq
  la r1, s_op_eq
  call emit_str
  jmp eq_loop
:eq_done
  ldw r14, r15, 0
  ldw r5, r15, 4
  addi r15, r15, 8
  ret

# < <= > >=
:parse_rel
  addi r15, r15, -8
  stw r14, r15, 0
  stw r5, r15, 4
  call parse_shift
:rel_loop
  la r2, v_tok
  ldw r5, r2, 0
  ldi r2, 60             # '<'
  beq r5, r2, rel_do
  ldi r2, 62             # '>'
  beq r5, r2, rel_do
  ldi r2, 22             # '<='
  beq r5, r2, rel_do
  ldi r2, 23             # '>='
  bne r5, r2, rel_done
:rel_do
  call next_tok
  la r1, s_push_r1
  call emit_str
  call parse_shift
  la r1, s_pop_r2
  call emit_str
  ldi r2, 60
  beq r5, r2, rel_lt
  ldi r2, 22
  beq r5, r2, rel_le
  ldi r2, 62
  beq r5, r2, rel_gt
  la r1, s_op_ge
  call emit_str
  jmp rel_loop
:rel_lt
  la r1, s_op_lt
  call emit_str
  jmp rel_loop
:rel_le
  la r1, s_op_le
  call emit_str
  jmp rel_loop
:rel_gt
  la r1, s_op_gt
  call emit_str
  jmp rel_loop
:rel_done
  ldw r14, r15, 0
  ldw r5, r15, 4
  addi r15, r15, 8
  ret

# << >>
:parse_shift
  addi r15, r15, -8
  stw r14, r15, 0
  stw r5, r15, 4
  call parse_add
:sh_loop
  la r2, v_tok
  ldw r5, r2, 0
  ldi r2, 26             # <<
  beq r5, r2, sh_do
  ldi r2, 27             # >>
  bne r5, r2, sh_done
:sh_do
  call next_tok
  la r1, s_push_r1
  call emit_str
  call parse_add
  la r1, s_pop_r2
  call emit_str
  ldi r2, 26
  beq r5, r2, sh_l
  la r1, s_op_sar
  call emit_str
  jmp sh_loop
:sh_l
  la r1, s_op_shl
  call emit_str
  jmp sh_loop
:sh_done
  ldw r14, r15, 0
  ldw r5, r15, 4
  addi r15, r15, 8
  ret

# + -
:parse_add
  addi r15, r15, -8
  stw r14, r15, 0
  stw r5, r15, 4
  call parse_mul
:add_loop
  la r2, v_tok
  ldw r5, r2, 0
  ldi r2, 43             # '+'
  beq r5, r2, add_do
  ldi r2, 45             # '-'
  bne r5, r2, add_done
:add_do
  call next_tok
  la r1, s_push_r1
  call emit_str
  call parse_mul
  la r1, s_pop_r2
  call emit_str
  ldi r2, 43
  beq r5, r2, add_p
  la r1, s_op_sub
  call emit_str
  jmp add_loop
:add_p
  la r1, s_op_add
  call emit_str
  jmp add_loop
:add_done
  ldw r14, r15, 0
  ldw r5, r15, 4
  addi r15, r15, 8
  ret

# * / %
:parse_mul
  addi r15, r15, -8
  stw r14, r15, 0
  stw r5, r15, 4
  call parse_unary
:mul_loop
  la r2, v_tok
  ldw r5, r2, 0
  ldi r2, 42             # '*'
  beq r5, r2, mul_do
  ldi r2, 47             # '/'
  beq r5, r2, mul_do
  ldi r2, 37             # '%'
  bne r5, r2, mul_done
:mul_do
  call next_tok
  la r1, s_push_r1
  call emit_str
  call parse_unary
  la r1, s_pop_r2
  call emit_str
  ldi r2, 42
  beq r5, r2, mul_m
  ldi r2, 47
  beq r5, r2, mul_d
  la r1, s_op_mod
  call emit_str
  jmp mul_loop
:mul_m
  la r1, s_op_mul
  call emit_str
  jmp mul_loop
:mul_d
  la r1, s_op_div
  call emit_str
  jmp mul_loop
:mul_done
  ldw r14, r15, 0
  ldw r5, r15, 4
  addi r15, r15, 8
  ret

# Unary: -, !, &ident
:parse_unary
  addi r15, r15, -4
  stw r14, r15, 0
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 45             # '-'
  bne r1, r2, un_not
  call next_tok
  call parse_unary
  la r1, s_op_neg
  call emit_str
  jmp un_ret
:un_not
  ldi r2, 33             # '!'
  bne r1, r2, un_amp
  call next_tok
  call parse_unary
  la r1, s_op_not
  call emit_str
  jmp un_ret
:un_amp
  ldi r2, 38             # '&'
  bne r1, r2, un_prim
  call next_tok
  # Address of local or global ident
  li32 r1, 0x84000
  call find_local
  bne r1, r0, un_aloc
  la r1, s_la_r1_g
  call emit_str
  li32 r1, 0x84000
  call emit_str
  ldi r1, 10
  putc r1
  call next_tok
  jmp un_ret
:un_aloc
  ldw r2, r1, 4          # fp offset
  la r1, s_addi_r1_fp
  call emit_str
  mov r1, r2
  call emit_int
  ldi r1, 10
  putc r1
  call next_tok
  jmp un_ret
:un_prim
  call parse_primary
:un_ret
  ldw r14, r15, 0
  addi r15, r15, 4
  ret

# Primary: NUM, STR, (expr), IDENT (call / array / assign / load)
:parse_primary
  addi r15, r15, -52
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  stw r7, r15, 12
  stw r8, r15, 16
  # [r15+20 .. r15+51] = saved ident name (32B)

  la r2, v_tok
  ldw r1, r2, 0

  # NUM
  ldi r2, 2
  bne r1, r2, pr_str
  la r2, v_val
  ldw r5, r2, 0
  call next_tok
  la r1, s_li32_r1
  call emit_str
  mov r1, r5
  call emit_int
  ldi r1, 10
  putc r1
  jmp pr_ret

:pr_str
  ldi r2, 3
  bne r1, r2, pr_paren
  la r2, v_val
  ldw r5, r2, 0
  call next_tok
  la r1, s_la_r1_str
  call emit_str
  mov r1, r5
  call emit_int
  ldi r1, 10
  putc r1
  jmp pr_ret

:pr_paren
  ldi r2, 40             # '('
  bne r1, r2, pr_ident
  call next_tok
  call parse_expr
  ldi r1, 41             # ')'
  call expect
  jmp pr_ret

:pr_ident
  ldi r2, 1              # TOK_IDENT
  beq r1, r2, pr_id_ok
  la r1, s_err_expr
  call die
:pr_id_ok
  addi r1, r15, 20
  li32 r2, 0x84000
  call strcpy
  call next_tok

  # Function call: ident(...)
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 40             # '('
  bne r1, r2, pr_var
  call next_tok
  ldi r5, 0              # arg count
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 41             # ')'
  beq r1, r2, pr_call_go
:pr_arg_loop
  call parse_expr
  la r1, s_push_r1
  call emit_str
  addi r5, r5, 1
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 44             # ','
  bne r1, r2, pr_call_go
  call next_tok
  jmp pr_arg_loop
:pr_call_go
  ldi r1, 41
  call expect
  la r1, s_call_f
  call emit_str
  addi r1, r15, 20
  call emit_str
  ldi r1, 10
  putc r1
  beq r5, r0, pr_ret
  # Clean args: addi r15, r15, <n*4>
  la r1, s_add_sp
  call emit_str
  shli r1, r5, 2
  call emit_int
  ldi r1, 10
  putc r1
  jmp pr_ret

# Variable / Array access / Assignment
:pr_var
  # Look up in locals first, then globals
  addi r1, r15, 20
  call find_local
  bne r1, r0, pr_loc
  addi r1, r15, 20
  call find_global
  bne r1, r0, pr_glob
  la r1, s_err_undef
  call die

:pr_loc
  ldw r5, r1, 0          # r5 = ty (0=int, 1=char*, 2=int*)
  ldw r6, r1, 4          # r6 = fp_offset
  ldi r7, 1              # r7 = is_local (1)
  jmp pr_vchk

:pr_glob
  ldw r5, r1, 0          # r5 = ty (0=int, 1=char*, 2=int*, 3=char[], 4=int[])
  ldi r7, 0              # r7 = is_local (0)

:pr_vchk
  la r2, v_tok
  ldw r1, r2, 0
  ldi r2, 91             # '[' indexing?
  beq r1, r2, pr_idx
  ldi r2, 61             # '=' scalar assign?
  beq r1, r2, pr_assign

  # Plain rvalue load
  bne r7, r0, pr_ld_loc
  # Global: if array (ty >= 3), load address; else load word
  ldi r2, 3
  blt r5, r2, pr_ld_gscalar
  la r1, s_la_r1_g
  call emit_str
  addi r1, r15, 20
  call emit_str
  ldi r1, 10
  putc r1
  jmp pr_ret
:pr_ld_gscalar
  la r1, s_la_r2_g
  call emit_str
  addi r1, r15, 20
  call emit_str
  la r1, s_ldw_r1_r2
  call emit_str
  jmp pr_ret
:pr_ld_loc
  la r1, s_ldw_fp
  call emit_str
  mov r1, r6
  call emit_int
  ldi r1, 10
  putc r1
  jmp pr_ret

# Scalar assignment: ident = expr
:pr_assign
  call next_tok
  call parse_expr
  bne r7, r0, pr_st_loc
  la r1, s_la_r2_g
  call emit_str
  addi r1, r15, 20
  call emit_str
  la r1, s_stw_r1_r2
  call emit_str
  jmp pr_ret
:pr_st_loc
  la r1, s_stw_fp
  call emit_str
  mov r1, r6
  call emit_int
  ldi r1, 10
  putc r1
  jmp pr_ret

# Indexed access: ident[idx] or ident[idx] = expr
:pr_idx
  call next_tok          # consume '['
  # Compute base pointer into r1, push it
  bne r7, r0, pr_idx_loc
  ldi r2, 3
  blt r5, r2, pr_idx_gptr
  # Global array: base = &g_name
  la r1, s_la_r1_g
  call emit_str
  addi r1, r15, 20
  call emit_str
  ldi r1, 10
  putc r1
  jmp pr_idx_push
:pr_idx_gptr
  # Global pointer variable: load pointer value
  la r1, s_la_r2_g
  call emit_str
  addi r1, r15, 20
  call emit_str
  la r1, s_ldw_r1_r2
  call emit_str
  jmp pr_idx_push
:pr_idx_loc
  # Local pointer variable: load pointer from fp+off
  la r1, s_ldw_fp
  call emit_str
  mov r1, r6
  call emit_int
  ldi r1, 10
  putc r1
:pr_idx_push
  la r1, s_push_r1
  call emit_str
  call parse_expr        # idx -> r1
  ldi r1, 93             # ']'
  call expect
  # Determine element size: byte if ty==1 (char*) or ty==3 (char[]), else word (<<2)
  ldi r8, 1              # r8 = is_byte
  ldi r2, 1
  beq r5, r2, pr_idx_addr
  ldi r2, 3
  beq r5, r2, pr_idx_addr
  ldi r8, 0              # word element
  la r1, s_shli_r1_2
  call emit_str
:pr_idx_addr
  la r1, s_pop_r2
  call emit_str
  la r1, s_op_add        # r1 = base + scaled_idx
  call emit_str

  # Check if followed by '=' (indexed assignment)
  la r2, v_tok
  ldw r2, r2, 0
  ldi r3, 61             # '='
  beq r2, r3, pr_idx_set

  # Indexed load
  bne r8, r0, pr_idx_ldb
  la r1, s_ldw_r1_r1
  call emit_str
  jmp pr_ret
:pr_idx_ldb
  la r1, s_ldb_r1_r1
  call emit_str
  jmp pr_ret

:pr_idx_set
  call next_tok          # consume '='
  la r1, s_push_r1       # push elem addr
  call emit_str
  call parse_expr        # rhs -> r1
  la r1, s_pop_r2        # pop elem addr -> r2
  call emit_str
  bne r8, r0, pr_idx_stb
  la r1, s_stw_r1_r2
  call emit_str
  jmp pr_ret
:pr_idx_stb
  la r1, s_stb_r1_r2
  call emit_str

:pr_ret
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  ldw r7, r15, 12
  ldw r8, r15, 16
  addi r15, r15, 52
  ret

# ======================== DATA SECTION EMITTERS ========================

:emit_strings
  addi r15, r15, -12
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  ldi r5, 0
  la r2, v_scnt
  ldw r6, r2, 0
:es_loop
  beq r5, r6, es_end
  la r1, s_str_lbl
  call emit_str
  mov r1, r5
  call emit_int
  la r1, s_str_mid
  call emit_str
  li32 r2, 0x80000
  shli r3, r5, 2
  add r2, r2, r3
  ldw r1, r2, 0
  call emit_str
  la r1, s_str_end
  call emit_str
  addi r5, r5, 1
  jmp es_loop
:es_end
  la r1, s_align4
  call emit_str
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  addi r15, r15, 12
  ret

:emit_globals
  addi r15, r15, -12
  stw r14, r15, 0
  stw r5, r15, 4
  stw r6, r15, 8
  li32 r5, 0x50000
  la r2, v_gcnt
  ldw r6, r2, 0
:eg_loop
  beq r6, r0, eg_end
  la r1, s_g_lbl
  call emit_str
  addi r1, r5, 8
  call emit_str
  la r1, s_g_bss
  call emit_str
  ldw r1, r5, 4          # size rounded up to 4-byte alignment: (sz+3) & ~3
  addi r1, r1, 3
  shri r1, r1, 2
  shli r1, r1, 2
  call emit_int
  ldi r1, 10
  putc r1
  addi r5, r5, 40
  addi r6, r6, -1
  jmp eg_loop
:eg_end
  ldw r14, r15, 0
  ldw r5, r15, 4
  ldw r6, r15, 8
  addi r15, r15, 12
  ret

# ======================== STATIC VARIABLES & STRINGS ========================
  .align4
:v_src
  .word 0
:v_tok
  .word 0
:v_val
  .word 0
:v_gcnt
  .word 0
:v_lcnt
  .word 0
:v_lslot
  .word 0
:v_lbl
  .word 0
:v_scnt
  .word 0
:v_sptr
  .word 0
:v_epilogue
  .word 0

:kw_int
  .str "int"
:kw_char
  .str "char"
:kw_void
  .str "void"
:kw_if
  .str "if"
:kw_else
  .str "else"
:kw_while
  .str "while"
:kw_return
  .str "return"

:s_err_syn
  .str "c0: syntax error"
:s_err_expr
  .str "c0: bad expr"
:s_err_undef
  .str "c0: undef var"

:s_preamble
  .str ":_start\n  call f_main\n  halt r1\n:f_getc\n  getc r1\n  ret\n:f_putc\n  ldw r1, r15, 0\n  putc r1\n  ret\n:f_puterr\n  ldw r1, r15, 0\n  puterr r1\n  ret\n:f_exit\n  ldw r1, r15, 0\n  halt r1\n"

:s_fn_pfx
  .str ":f_"
:s_fn_pro
  .str "\n  addi r15, r15, -4\n  stw r14, r15, 0\n  addi r15, r15, -4\n  stw r13, r15, 0\n  mov r13, r15\n  addi r15, r15, -256\n"
:s_fn_epi
  .str "  mov r15, r13\n  ldw r13, r15, 0\n  ldw r14, r15, 4\n  addi r15, r15, 8\n  ret\n"

:s_lbl_pfx
  .str "__L"
:s_jmp
  .str "  jmp "
:s_beq_r1_0
  .str "  beq r1, r0, "
:s_bne_r1_0
  .str "  bne r1, r0, "
:s_ldi_r1_0
  .str "  ldi r1, 0\n"
:s_ldi_r1_1
  .str "  ldi r1, 1\n"
:s_li32_r1
  .str "  li32 r1, "
:s_la_r1_str
  .str "  la r1, __str_"
:s_la_r1_g
  .str "  la r1, g_"
:s_la_r2_g
  .str "  la r2, g_"
:s_ldw_r1_r2
  .str "\n  ldw r1, r2, 0\n"
:s_stw_r1_r2
  .str "\n  stw r1, r2, 0\n"
:s_stb_r1_r2
  .str "  stb r1, r2, 0\n"
:s_ldw_r1_r1
  .str "  ldw r1, r1, 0\n"
:s_ldb_r1_r1
  .str "  ldb r1, r1, 0\n"
:s_ldw_fp
  .str "  ldw r1, r13, "
:s_stw_fp
  .str "  stw r1, r13, "
:s_addi_r1_fp
  .str "  addi r1, r13, "
:s_push_r1
  .str "  addi r15, r15, -4\n  stw r1, r15, 0\n"
:s_pop_r2
  .str "  ldw r2, r15, 0\n  addi r15, r15, 4\n"
:s_call_f
  .str "  call f_"
:s_add_sp
  .str "  addi r15, r15, "
:s_shli_r1_2
  .str "  shli r1, r1, 2\n"

:s_op_add
  .str "  add r1, r2, r1\n"
:s_op_sub
  .str "  sub r1, r2, r1\n"
:s_op_mul
  .str "  mul r1, r2, r1\n"
:s_op_div
  .str "  div r1, r2, r1\n"
:s_op_mod
  .str "  mod r1, r2, r1\n"
:s_op_and
  .str "  and r1, r2, r1\n"
:s_op_or
  .str "  or r1, r2, r1\n"
:s_op_xor
  .str "  xor r1, r2, r1\n"
:s_op_shl
  .str "  shl r1, r2, r1\n"
:s_op_sar
  .str "  sar r1, r2, r1\n"
:s_op_eq
  .str "  eq r1, r2, r1\n"
:s_op_ne
  .str "  ne r1, r2, r1\n"
:s_op_lt
  .str "  lt r1, r2, r1\n"
:s_op_le
  .str "  le r1, r2, r1\n"
:s_op_gt
  .str "  gt r1, r2, r1\n"
:s_op_ge
  .str "  ge r1, r2, r1\n"
:s_op_neg
  .str "  sub r1, r0, r1\n"
:s_op_not
  .str "  eq r1, r1, r0\n"

:s_str_lbl
  .str ":__str_"
:s_str_mid
  .str "\n  .str \""
:s_str_end
  .str "\"\n"
:s_align4
  .str "  .align4\n"
:s_g_lbl
  .str ":g_"
:s_g_bss
  .str "\n  .bss "
