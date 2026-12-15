# Parallel Bootstrap Tree (Direction B): MiniC-0 Compiler written in Forth!
# Runs inside forth0.bin (built directly from 124B stage0/hex0.bin).
# Completely independent of stage0/hex1.hex0, stage1/asm0.hex1, and stage2/c0.asm!
#
# Usage: forth0.bin < (minic.fth + "\n" + C_source) > output.asm

# --- Readable aliases & memory addresses ---
: dup d ; : drop p ; : swap s ; : over o ;
: not 0 = ; : ne = not ; : gt swap < ; : le gt not ; : ge < not ;
: inc dup @ 1 + swap ! ;

: SRC     0x70000 ;
: GSYMS   0x90000 ;
: LSYMS   0x94000 ;
: SPOOL   0x96000 ;
: SOFFS   0x9E000 ;
: TOKSTR  0x9F000 ;
: NSTK    0xA0000 ;

: V_POS   0xA1000 ;
: V_TOK   0xA1004 ;
: V_VAL   0xA1008 ;
: V_GCNT  0xA100C ;
: V_LCNT  0xA1010 ;
: V_LSLOT 0xA1014 ;
: V_LBL   0xA1018 ;
: V_SCNT  0xA101C ;
: V_SPTR  0xA1020 ;
: V_EPI   0xA1024 ;
: V_NTOP  0xA1028 ;
: V_PEXPR 0xA102C ;
: V_PSTMT 0xA1030 ;
: V_PBLK  0xA1034 ;
: V_T1    0xA1040 ;
: V_T2    0xA1044 ;
: V_FNM   0xA1048 ;

# --- Low-level string & output helpers ---
: puts B dup c dup W e 1 + R drop drop ;
: puterr_s B dup c dup W x 1 + R drop drop ;
: die puterr_s 10 x 1 q ;

: putu
  dup 10 ge I dup 10 / putu T
  10 % 48 + e ;

: puti
  dup 0 < I 45 e 0 swap - T
  putu ;

: nl 10 e ;
: new_lbl V_LBL @ dup 1 + V_LBL ! ;
: emit_lref "__L" puts puti ;
: emit_ldef ":__L" puts puti nl ;

: strcpy
  V_T2 ! V_T1 !
  B
    V_T2 @ c dup V_T1 @ w
    0 ne I V_T1 inc V_T2 inc 1 E 0 T
  W R ;

: streq
  V_T2 ! V_T1 !
  B
    V_T1 @ c V_T2 @ c = I
      V_T1 @ c 0 = I 1 0
      E V_T1 inc V_T2 inc 1 T
    E 0 0 T
  W R ;

# --- Lexer ---
: cur_ch V_POS @ c ;
: adv V_POS inc ;

: is_id
  dup 95 = I drop 1
  E dup 48 ge over 58 < & I drop 1
  E dup 65 ge over 91 < & I drop 1
  E dup 97 ge swap 123 < & I 1 E 0 T T T T ;

: is_dig dup 48 ge swap 58 < & ;

: skip_ws
  B
    cur_ch dup 0 = I drop 0
    E dup 33 < I drop adv 1
    E 47 = I
      V_POS @ 1 + c 47 = I
        adv adv
        B cur_ch dup 0 ne swap 10 ne & W adv R 1
      E V_POS @ 1 + c 42 = I
        adv adv
        B cur_ch 0 ne I
            cur_ch 42 = V_POS @ 1 + c 47 = & I adv adv 0 E adv 1 T
          E 0 T W R 1
      E 0 T T
    E 0 T T T
  W R ;

: lex_num
  0 V_VAL !
  cur_ch 48 = V_POS @ 1 + c 120 = V_POS @ 1 + c 88 = | & I
    adv adv
    B cur_ch dup is_dig I 48 - V_VAL @ 4 l | V_VAL ! adv 1
      E dup 65 ge over 71 < & I 55 - V_VAL @ 4 l | V_VAL ! adv 1
      E dup 97 ge over 103 < & I 87 - V_VAL @ 4 l | V_VAL ! adv 1
      E drop 0 T T T W R
  E
    B cur_ch is_dig W cur_ch 48 - V_VAL @ 10 * + V_VAL ! adv R
  T
  2 V_TOK ! ;

: lex_char
  adv cur_ch adv
  dup 92 = I
    drop cur_ch adv
    dup 110 = I drop 10
    E dup 114 = I drop 13
    E dup 116 = I drop 9
    E dup 48 = I drop 0 T T T T
  T
  cur_ch 39 = I adv T
  V_VAL ! 2 V_TOK ! ;

: lex_str
  adv
  V_SCNT @ dup 1 + V_SCNT !
  dup V_VAL !
  2 l SOFFS + V_SPTR @ swap !
  B cur_ch dup 0 ne swap 34 ne & W
    cur_ch dup V_SPTR @ w V_SPTR inc adv
    92 = cur_ch 0 ne & I cur_ch V_SPTR @ w V_SPTR inc adv T
  R
  cur_ch 34 = I adv T
  0 V_SPTR @ w V_SPTR inc
  3 V_TOK ! ;

: lex_ident
  TOKSTR
  B cur_ch is_id W cur_ch over w 1 + adv R
  0 swap w
  TOKSTR "int" streq I 10 V_TOK !
  E TOKSTR "char" streq I 11 V_TOK !
  E TOKSTR "void" streq I 12 V_TOK !
  E TOKSTR "if" streq I 13 V_TOK !
  E TOKSTR "else" streq I 14 V_TOK !
  E TOKSTR "while" streq I 15 V_TOK !
  E TOKSTR "return" streq I 16 V_TOK !
  E 1 V_TOK ! T T T T T T T ;

: next_tok
  skip_ws
  cur_ch dup 0 = I drop 0 V_TOK !
  E dup is_dig I drop lex_num
  E dup 39 = I drop lex_char
  E dup 34 = I drop lex_str
  E dup is_id I drop lex_ident
  E
    adv cur_ch   # c1 c2
    over 61 = over 61 = & I drop drop adv 20 V_TOK !
    E over 33 = over 61 = & I drop drop adv 21 V_TOK !
    E over 60 = over 61 = & I drop drop adv 22 V_TOK !
    E over 62 = over 61 = & I drop drop adv 23 V_TOK !
    E over 38 = over 38 = & I drop drop adv 24 V_TOK !
    E over 124 = over 124 = & I drop drop adv 25 V_TOK !
    E over 60 = over 60 = & I drop drop adv 26 V_TOK !
    E over 62 = over 62 = & I drop drop adv 27 V_TOK !
    E drop V_TOK ! T T T T T T T T
  T T T T T ;

: expect V_TOK @ ne I "minic.fth: syntax err" die T next_tok ;

# --- Symbol tables ---
# add_global ( name ty sz -- )
: add_global
  V_GCNT @ dup 1 + V_GCNT ! 40 * GSYMS +
  # stack: name ty sz entry
  swap over 4 + !     # entry.sz = sz
  swap over !         # entry.ty = ty
  8 + swap strcpy ;

: find_global
  V_FNM !
  0
  B dup V_GCNT @ < I
    dup 40 * GSYMS + dup 8 + V_FNM @ streq I swap drop 0
    E drop 1 + 1 T
  E drop 0 0 T W R ;

: add_local
  V_LCNT @ dup 1 + V_LCNT ! 40 * LSYMS +
  swap over 4 + !
  swap over !
  8 + swap strcpy ;

: find_local
  V_FNM !
  V_LCNT @
  B dup 0 gt I
    1 - dup 40 * LSYMS + dup 8 + V_FNM @ streq I swap drop 0
    E drop 1 T
  E drop 0 0 T W R ;

# Re-entrant name stack
: push_name
  V_NTOP @ dup 32 + V_NTOP ! NSTK + dup TOKSTR strcpy ;
: pop_name V_NTOP @ 32 - V_NTOP ! ;

# --- Type parser -> 0=int/void, 1=char*, 2=int*, 11=char ---
: parse_type
  V_TOK @ next_tok
  V_TOK @ 42 = I
    next_tok 11 = I 1 E 2 T
  E
    11 = I 11 E 0 T
  T ;

# --- Codegen snippets ---
: e_push "  addi r15, r15, -4\n  stw r1, r15, 0\n" puts ;
: e_pop2 "  ldw r2, r15, 0\n  addi r15, r15, 4\n" puts ;
: call_expr V_PEXPR @ g ;
: call_stmt V_PSTMT @ g ;
: call_blk  V_PBLK  @ g ;

: emit_vload
  I
    "  ldw r1, r13, " puts puti nl drop drop
  E
    drop 3 ge I
      "  la r1, g_" puts puts nl
    E
      "  la r2, g_" puts puts "\n  ldw r1, r2, 0\n" puts
    T
  T ;

: emit_vstore
  I
    "  stw r1, r13, " puts puti nl drop
  E
    drop "  la r2, g_" puts puts "\n  stw r1, r2, 0\n" puts
  T ;

: V_VN 0xA1050 ;
: V_VT 0xA1054 ;
: V_VO 0xA1058 ;
: V_VL 0xA105C ;

# Save/restore var info on Forth data stack around recursive call_expr!
: parse_primary
  V_TOK @ 2 = I
    "  li32 r1, " puts V_VAL @ puti nl next_tok
  E V_TOK @ 3 = I
    "  la r1, __str_" puts V_VAL @ puti nl next_tok
  E V_TOK @ 40 = I
    next_tok call_expr 41 expect
  E V_TOK @ 1 ne I
    "minic.fth: bad expr" die
  E
    push_name next_tok   # stack: name
    V_TOK @ 40 = I       # Function call
      next_tok 0
      V_TOK @ 41 ne I
        B call_expr e_push 1 +
          V_TOK @ 44 = I next_tok 1 E 0 T
        W R
      T
      41 expect
      "  call f_" puts over puts nl
      dup 0 gt I "  addi r15, r15, " puts 4 * puti nl E drop T
      drop pop_name
    E
      dup find_local dup 0 ne I
        dup @ swap 4 + @ 1
      E
        drop dup find_global dup 0 = I "minic.fth: undef" die T
        @ 0 0
      T
      # stack: name ty off is_loc
      V_TOK @ 91 = I     # '[' indexing
        next_tok
        # Save ty & load base
        V_VL ! V_VO ! V_VT ! V_VN !
        V_VN @ V_VT @ V_VO @ V_VL @ emit_vload
        V_VT @ 1 = V_VT @ 3 = |   # push is_byte on Forth stack!
        e_push call_expr 93 expect
        dup not I "  shli r1, r1, 2\n" puts T
        e_pop2 "  add r1, r2, r1\n" puts
        V_TOK @ 61 = I
          next_tok e_push call_expr e_pop2
          I "  stb r1, r2, 0\n" puts E "  stw r1, r2, 0\n" puts T
        E
          I "  ldb r1, r1, 0\n" puts E "  ldw r1, r1, 0\n" puts T
        T
        pop_name
      E V_TOK @ 61 = I   # '=' scalar assign
        next_tok
        # Keep (name off is_loc) across call_expr!
        # stack: name ty off is_loc -> drop ty
        V_VL ! V_VO ! drop V_VN !
        V_VN @ V_VO @ V_VL @
        call_expr
        emit_vstore
        pop_name
      E
        emit_vload
        pop_name
      T T
    T
  T T T T ;

: parse_unary
  V_TOK @ 45 = I next_tok parse_unary "  sub r1, r0, r1\n" puts
  E V_TOK @ 33 = I next_tok parse_unary "  eq r1, r1, r0\n" puts
  E V_TOK @ 38 = I
    next_tok TOKSTR find_local dup 0 ne I
      "  addi r1, r13, " puts 4 + @ puti nl
    E
      drop "  la r1, g_" puts TOKSTR puts nl
    T next_tok
  E parse_primary T T T ;

: parse_mul
  parse_unary
  B V_TOK @ dup 42 = over 47 = | swap 37 = | W
    V_TOK @ next_tok e_push parse_unary e_pop2
    dup 42 = I drop "  mul r1, r2, r1\n" puts
    E 47 = I "  div r1, r2, r1\n" puts
    E "  mod r1, r2, r1\n" puts T T
  R ;

: parse_add
  parse_mul
  B V_TOK @ dup 43 = swap 45 = | W
    V_TOK @ next_tok e_push parse_mul e_pop2
    43 = I "  add r1, r2, r1\n" puts E "  sub r1, r2, r1\n" puts T
  R ;

: parse_shift
  parse_add
  B V_TOK @ dup 26 = swap 27 = | W
    V_TOK @ next_tok e_push parse_add e_pop2
    26 = I "  shl r1, r2, r1\n" puts E "  sar r1, r2, r1\n" puts T
  R ;

: parse_rel
  parse_shift
  B V_TOK @ dup 60 = over 62 = | over 22 = | swap 23 = | W
    V_TOK @ next_tok e_push parse_shift e_pop2
    dup 60 = I drop "  lt r1, r2, r1\n" puts
    E dup 22 = I drop "  le r1, r2, r1\n" puts
    E 62 = I "  gt r1, r2, r1\n" puts
    E "  ge r1, r2, r1\n" puts T T T
  R ;

: parse_eq
  parse_rel
  B V_TOK @ dup 20 = swap 21 = | W
    V_TOK @ next_tok e_push parse_rel e_pop2
    20 = I "  eq r1, r2, r1\n" puts E "  ne r1, r2, r1\n" puts T
  R ;

: parse_band
  parse_eq
  B V_TOK @ 38 = W next_tok e_push parse_eq e_pop2 "  and r1, r2, r1\n" puts R ;

: parse_bxor
  parse_band
  B V_TOK @ 94 = W next_tok e_push parse_band e_pop2 "  xor r1, r2, r1\n" puts R ;

: parse_bor
  parse_bxor
  B V_TOK @ 124 = W next_tok e_push parse_bxor e_pop2 "  or r1, r2, r1\n" puts R ;

: parse_land
  parse_bor
  B V_TOK @ 24 = W
    next_tok new_lbl new_lbl   # l_false l_end
    "  beq r1, r0, " puts over emit_lref nl
    parse_bor
    "  beq r1, r0, " puts over emit_lref nl
    "  ldi r1, 1\n  jmp " puts dup emit_lref nl
    swap emit_ldef
    "  ldi r1, 0\n" puts
    emit_ldef
  R ;

: parse_lor
  parse_land
  B V_TOK @ 25 = W
    next_tok new_lbl new_lbl   # l_true l_end
    "  bne r1, r0, " puts over emit_lref nl
    parse_land
    "  bne r1, r0, " puts over emit_lref nl
    "  ldi r1, 0\n  jmp " puts dup emit_lref nl
    swap emit_ldef
    "  ldi r1, 1\n" puts
    emit_ldef
  R ;

h V_PEXPR !
: parse_expr parse_lor ;

# --- Statements ---
h V_PBLK !
: parse_block
  123 expect
  B V_TOK @ dup 0 ne swap 125 ne & W call_stmt R
  125 expect ;

: V_SOFF 0xA1060 ;
: V_STY  0xA1064 ;
h V_PSTMT !
: parse_stmt
  V_TOK @ 123 = I parse_block
  E V_TOK @ dup 10 = swap 11 = | I
    parse_type dup 11 = I drop 0 T V_STY !
    V_LSLOT @ 1 + dup V_LSLOT ! 4 * 0 swap - V_SOFF !
    TOKSTR V_STY @ V_SOFF @ add_local
    next_tok
    V_TOK @ 61 = I
      V_SOFF @ next_tok parse_expr
      "  stw r1, r13, " puts puti nl
    T
    59 expect
  E V_TOK @ 13 = I   # if
    next_tok 40 expect parse_expr 41 expect
    new_lbl
    "  beq r1, r0, " puts dup emit_lref nl
    call_stmt
    V_TOK @ 14 = I
      next_tok new_lbl
      "  jmp " puts dup emit_lref nl
      swap emit_ldef
      call_stmt
      emit_ldef
    E
      emit_ldef
    T
  E V_TOK @ 15 = I   # while
    next_tok new_lbl new_lbl   # l_cond l_end
    over emit_ldef
    40 expect parse_expr 41 expect
    "  beq r1, r0, " puts dup emit_lref nl
    call_stmt
    "  jmp " puts over emit_lref nl
    emit_ldef drop
  E V_TOK @ 16 = I   # return
    next_tok
    V_TOK @ 59 ne I parse_expr T
    59 expect
    "  jmp " puts V_EPI @ emit_lref nl
  E
    V_TOK @ 59 ne I parse_expr T
    59 expect
  T T T T T ;

# --- Top-level declarations ---
: V_PCNT 0xA1068 ;
: parse_top
  parse_type V_STY !
  push_name next_tok   # stack: name
  V_TOK @ 40 = I       # Function
    next_tok 0 V_LCNT ! 0 V_LSLOT ! 0 V_PCNT !
    V_TOK @ 41 ne I
      B
        parse_type dup 11 = I drop 0 T
        TOKSTR swap V_PCNT @ add_local
        V_PCNT inc next_tok
        V_TOK @ 44 = I next_tok 1 E 0 T
      W R
    T
    41 expect
    V_TOK @ 59 = I
      next_tok drop pop_name
    E
      # Fix param offsets: param k -> 8 + (pcnt - 1 - k) * 4
      0
      B dup V_PCNT @ < W
        V_PCNT @ over - 1 - 4 * 8 +
        over 40 * LSYMS + 4 + !
        1 +
      R drop
      new_lbl V_EPI !
      ":f_" puts dup puts
      "\n  addi r15, r15, -4\n  stw r14, r15, 0\n  addi r15, r15, -4\n  stw r13, r15, 0\n  mov r13, r15\n  addi r15, r15, -256\n" puts
      parse_block
      V_EPI @ emit_ldef
      "  mov r15, r13\n  ldw r13, r15, 0\n  ldw r14, r15, 4\n  addi r15, r15, 8\n  ret\n" puts
      drop pop_name
    T
  E V_TOK @ 91 = I     # Global array
    next_tok V_VAL @ 2 expect 93 expect 59 expect
    V_STY @ 11 = I
      3 swap add_global
    E
      4 * 4 swap add_global
    T pop_name
  E                    # Global scalar
    V_STY @ dup 11 = I drop 0 T 4 add_global
    59 expect pop_name
  T T ;

# --- Entrypoint: reads C source from remainder of stdin, emits asm0 ---
: compile_c
  SRC
  B k dup 0 < not W over w 1 + R drop
  0 swap w
  SRC V_POS !
  SPOOL V_SPTR !
  0 V_GCNT ! 0 V_LCNT ! 0 V_LBL ! 0 V_SCNT ! 0 V_NTOP !

  ":_start\n  call f_main\n  halt r1\n:f_getc\n  getc r1\n  ret\n:f_putc\n  ldw r1, r15, 0\n  putc r1\n  ret\n:f_puterr\n  ldw r1, r15, 0\n  puterr r1\n  ret\n:f_exit\n  ldw r1, r15, 0\n  halt r1\n" puts

  next_tok
  B V_TOK @ 0 ne W parse_top R

  # Emit strings
  0
  B dup V_SCNT @ < W
    ":__str_" puts dup puti "\n  .str \"" puts
    dup 2 l SOFFS + @ puts "\"\n" puts
    1 +
  R drop
  "  .align4\n" puts

  # Emit globals in .bss
  0
  B dup V_GCNT @ < W
    dup 40 * GSYMS +
    ":g_" puts dup 8 + puts "\n  .bss " puts
    4 + @ 3 + 2 r 2 l puti nl
    1 +
  R drop
  0 q ;

compile_c
