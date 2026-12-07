%{
/* This file is part of cobcy, a COBOL compiler.
 *
 * Copyright (c) 1995-2008 by Mike Sharov <msharov@users.sourceforge.net>
 * This file is free software, distributed under the MIT License.
 *
 * The grammar.  Terminals push themselves on the token stack (cobcy.h) and
 * the semantic actions pop what they need and build ANVIL IR directly.
 * Actions that push a word of their own pass its text explicitly: the
 * scanner's buffers may already hold the lookahead token. */
#include "cobcy.h"

#include <stdio.h>

static long filler_index;

static void yyerror(const char *message);
int yylex(void);

static void push_word(stack_kind kind, const char *text)
{
    push_text(kind, text, 0);
}
%}
/* The dangling ELSE, the optional words and the clause lists of nested
 * statements; each conflict resolves to the shift, which binds to the
 * innermost construct. */
%expect 21
%token TOK_ACCEPT
%token TOK_ACCESS
%token TOK_ADD
%token TOK_ADVANCING
%token TOK_AFTER
%token TOK_ALL
%token TOK_ALPHABET
%token TOK_ALPHABETIC
%token TOK_ALPHABETIC_LOWER
%token TOK_ALPHABETIC_UPPER
%token TOK_ALPHANUMERIC
%token TOK_ALPHANUMERIC_EDITED
%token TOK_ALSO
%token TOK_ALTER
%token TOK_ALTERNATE
%token TOK_AND
%token TOK_ANY
%token TOK_ARE
%token TOK_AREA
%token TOK_AREAS
%token TOK_ASCENDING
%token TOK_ASSIGN
%token TOK_AT
%token TOK_AUTHOR
%token TOK_BEFORE
%token TOK_BINARY
%token TOK_BLANK
%token TOK_BLOCK
%token TOK_BOTTOM
%token TOK_BY
%token TOK_CALL
%token TOK_CANCEL
%token TOK_CD
%token TOK_CF
%token TOK_CH
%token TOK_CHARACTER
%token TOK_CHARACTERS
%token TOK_CLASS
%token TOK_CLOCK_UNITS
%token TOK_CLOSE
%token TOK_COBOL
%token TOK_CODE
%token TOK_CODE_SET
%token TOK_COLLATING
%token TOK_COLUMN
%token TOK_COMMA
%token TOK_COMMON
%token TOK_COMMUNICATION
%token TOK_COMP
%token TOK_COMPUTATIONAL
%token TOK_COMPUTE
%token TOK_CONFIGURATION
%token TOK_CONSOLE
%token TOK_CONTAINS
%token TOK_CONTENT
%token TOK_CONTINUE
%token TOK_CONTROL
%token TOK_CONTROLS
%token TOK_COPY
%token TOK_CORR
%token TOK_CORRESPONDING
%token TOK_COUNT
%token TOK_CURRENCY
%token TOK_DATA
%token TOK_DATE
%token TOK_DATE_COMPILED
%token TOK_DATE_WRITTEN
%token TOK_DAY
%token TOK_DAY_OF_WEEK
%token TOK_DE
%token TOK_DEBUG_CONTENTS
%token TOK_DEBUG_ITEM
%token TOK_DEBUG_LINE
%token TOK_DEBUG_NAME
%token TOK_DEBUG_SUB_1
%token TOK_DEBUG_SUB_2
%token TOK_DEBUG_SUB_3
%token TOK_DEBUGGING
%token TOK_DECIMAL_POINT
%token TOK_DECLARATIVES
%token TOK_DELETE
%token TOK_DELIMITED
%token TOK_DELIMITER
%token TOK_DEPENDING
%token TOK_DEPTH
%token TOK_DESCENDING
%token TOK_DESTINATION
%token TOK_DETAIL
%token TOK_DISABLE
%token TOK_DISPLAY
%token TOK_DIVIDE
%token TOK_DIVISION
%token TOK_DOWN
%token TOK_DUPLICATES
%token TOK_DYNAMIC
%token TOK_EGI
%token TOK_ELSIF
%token TOK_ELSE
%token TOK_EMI
%token TOK_ENABLE
%token TOK_END
%token TOK_END_ADD
%token TOK_END_CALL
%token TOK_END_COMPUTE
%token TOK_END_DELETE
%token TOK_END_DIVIDE
%token TOK_END_EVALUATE
%token TOK_END_IF
%token TOK_END_MULTIPLY
%token TOK_END_OF_PAGE
%token TOK_END_PERFORM
%token TOK_END_READ
%token TOK_END_RECEIVE
%token TOK_END_RETURN
%token TOK_END_REWRITE
%token TOK_END_SEARCH
%token TOK_END_START
%token TOK_END_STRING
%token TOK_END_SUBTRACT
%token TOK_END_UNSTRING
%token TOK_END_WRITE
%token TOK_ENTER
%token TOK_ENVIRONMENT
%token TOK_EOP
%token TOK_EQUAL
%token TOK_ERROR
%token TOK_ESI
%token TOK_EVALUATE
%token TOK_EVERY
%token TOK_EXCEPTION
%token TOK_EXIT
%token TOK_EXTEND
%token TOK_EXTERNAL
%token TOK_FALSE
%token TOK_FD
%token TOK_FILE
%token TOK_FILE_CONTROL
%token TOK_FILE_ID
%token TOK_FILLER
%token TOK_FINAL
%token TOK_FIRST
%token TOK_FOOTING
%token TOK_FOR
%token TOK_FROM
%token TOK_GENERATE
%token TOK_GIVING
%token TOK_GLOBAL
%token TOK_GO
%token TOK_GREATER
%token TOK_GREATER_EQ
%token TOK_GROUP
%token TOK_HEADING
%token TOK_HIGH_VALUE
%token TOK_I_O
%token TOK_I_O_CONTROL
%token TOK_IDENTIFICATION
%token TOK_IF
%token TOK_IN
%token TOK_INDEX
%token TOK_INDEXED
%token TOK_INDICATE
%token TOK_INITIAL
%token TOK_INITIALIZE
%token TOK_INITIATE
%token TOK_INPUT
%token TOK_INPUT_OUTPUT
%token TOK_INSPECT
%token TOK_INSTALLATION
%token TOK_INTO
%token TOK_INVALID
%token TOK_IS
%token TOK_JUST
%token TOK_JUSTIFIED
%token TOK_KEY
%token TOK_LABEL
%token TOK_LAST
%token TOK_LEADING
%token TOK_LEFT
%token TOK_LENGTH
%token TOK_LESS
%token TOK_LESS_EQ
%token TOK_LIMIT
%token TOK_LIMITS
%token TOK_LINAGE
%token TOK_LINAGE_COUNTER
%token TOK_LINE
%token TOK_LINE_COUNTER
%token TOK_LINES
%token TOK_LINKAGE
%token TOK_LOCK
%token TOK_LOW_VALUE
%token TOK_MEMORY
%token TOK_MERGE
%token TOK_MESSAGE
%token TOK_MODE
%token TOK_MODULES
%token TOK_MOVE
%token TOK_MULTIPLE
%token TOK_MULTIPLY
%token TOK_NATIVE
%token TOK_NEGATIVE
%token TOK_NEXT
%token TOK_NO
%token TOK_NOT
%token TOK_NUMBER
%token TOK_NUMERIC
%token TOK_NUMERIC_EDITED
%token TOK_OBJECT_COMPUTER
%token TOK_OCCURS
%token TOK_OF
%token TOK_OFF
%token TOK_OMITTED
%token TOK_ON
%token TOK_OPEN
%token TOK_OPTIONAL
%token TOK_OR
%token TOK_ORDER
%token TOK_ORGANIZATION
%token TOK_OTHER
%token TOK_OUTPUT
%token TOK_OVERFLOW
%token TOK_PACKED_DECIMAL
%token TOK_PADDING
%token TOK_PAGE
%token TOK_PAGE_COUNTER
%token TOK_PERFORM
%token TOK_PF
%token TOK_PH
%token TOK_PIC
%token TOK_PICTURE
%token TOK_PLUS
%token TOK_POINTER
%token TOK_POSITION
%token TOK_POSITIVE
%token TOK_PRINTING
%token TOK_PROCEDURE
%token TOK_PROCEDURES
%token TOK_PROCEED
%token TOK_PROGRAM
%token TOK_PROGRAM_ID
%token TOK_PURGE
%token TOK_QUEUE
%token TOK_QUOTE
%token TOK_RANDOM
%token TOK_RD
%token TOK_READ
%token TOK_RECEIVE
%token TOK_RECORD
%token TOK_RECORDS
%token TOK_REDEFINES
%token TOK_REEL
%token TOK_REFERENCE
%token TOK_REFERENCES
%token TOK_RELATIVE
%token TOK_RELEASE
%token TOK_REMAINDER
%token TOK_REMOVAL
%token TOK_RENAMES
%token TOK_REPLACE
%token TOK_REPLACING
%token TOK_REPORT
%token TOK_REPORTING
%token TOK_REPORTS
%token TOK_RERUN
%token TOK_RESERVE
%token TOK_RESET
%token TOK_RETURN
%token TOK_REVERSED
%token TOK_REWIND
%token TOK_REWRITE
%token TOK_RF
%token TOK_RH
%token TOK_RIGHT
%token TOK_ROUNDED
%token TOK_RUN
%token TOK_SAME
%token TOK_SD
%token TOK_SEARCH
%token TOK_SECTION
%token TOK_SECURITY
%token TOK_SEGMENT
%token TOK_SEGMENT_LIMIT
%token TOK_SELECT
%token TOK_SEND
%token TOK_SENTENCE
%token TOK_SEPARATE
%token TOK_SEQUENCE
%token TOK_SEQUENTIAL
%token TOK_SET
%token TOK_SIGN
%token TOK_SIZE
%token TOK_SORT
%token TOK_SORT_MERGE
%token TOK_SOURCE
%token TOK_SOURCE_COMPUTER
%token TOK_SPACE
%token TOK_SPACES
%token TOK_SPECIAL_NAMES
%token TOK_STANDARD
%token TOK_STANDARD_1
%token TOK_STANDARD_2
%token TOK_START
%token TOK_STATUS
%token TOK_STOP
%token TOK_STRING
%token TOK_SUB_QUEUE_1
%token TOK_SUB_QUEUE_2
%token TOK_SUB_QUEUE_3
%token TOK_SUBTRACT
%token TOK_SUM
%token TOK_SUPRESS
%token TOK_SYMBOLIC
%token TOK_SYNC
%token TOK_TABLE
%token TOK_TALLYING
%token TOK_TAPE
%token TOK_TERMINAL
%token TOK_TERMINATE
%token TOK_TEST
%token TOK_TEXT
%token TOK_THAN
%token TOK_THEN
%token TOK_THROUGH
%token TOK_THRU
%token TOK_TIME
%token TOK_TIMES
%token TOK_TO
%token TOK_TOP
%token TOK_TRAILING
%token TOK_TRUE
%token TOK_TYPE
%token TOK_UNIT
%token TOK_UNSTRING
%token TOK_UNTIL
%token TOK_UP
%token TOK_UPON
%token TOK_USAGE
%token TOK_USE
%token TOK_USING
%token TOK_VALUE
%token TOK_VALUES
%token TOK_VARYING
%token TOK_WHEN
%token TOK_WITH
%token TOK_WHILE
%token TOK_WORDS
%token TOK_WORKING_STORAGE
%token TOK_WRITE
%token TOK_ZERO
%token TOK_IDENTIFIER
%token TOK_MINUS
%token TOK_ASTERISK
%token TOK_SLASH
%token TOK_DOLLAR
%token TOK_SEMICOLON
%token TOK_PERIOD
%token TOK_LPAREN
%token TOK_RPAREN
%token TOK_INTEGER
%token TOK_FLOAT
%token TOK_PIC_TEXT
%%

program:	{ sem_start_program(); }
		identification_division
		environment_division
		data_division
		procedure_division
	;

identification_division:	TOK_IDENTIFICATION TOK_DIVISION TOK_PERIOD
		program_name
	;

program_name:	TOK_PROGRAM_ID TOK_PERIOD identifier prg_name_option TOK_PERIOD
		{ sem_program_name(); }
	;

prg_name_option:	optional_is common_initial optional_program
	|
	;

common_initial:		TOK_COMMON
	|		TOK_INITIAL
	;
environment_division:	TOK_ENVIRONMENT TOK_DIVISION TOK_PERIOD
		configuration_section
		input_output_section
	|
	;
configuration_section:	TOK_CONFIGURATION TOK_SECTION TOK_PERIOD
			source_computer
			object_computer
			special_names
	|
	;
source_computer:	TOK_SOURCE_COMPUTER TOK_PERIOD
			identifier source_debug_option TOK_PERIOD
			{ sem_discard(1); }
	|
	;
source_debug_option:	optional_with TOK_DEBUGGING TOK_MODE
	|
	;
object_computer:	TOK_OBJECT_COMPUTER TOK_PERIOD
			identifier memory_option TOK_PERIOD
			{ sem_object_computer(); }
	|
	;
memory_option:		TOK_MEMORY optional_size integer memsize_args
	|
	;
memsize_args:		TOK_WORDS
	|		TOK_CHARACTERS
	|		TOK_MODULES
	;
special_names:		TOK_SPECIAL_NAMES TOK_PERIOD special_name_list
	|
	;
special_name_list:	special_name_decl special_name_list
	|
	;
special_name_decl:	identifier TOK_IS identifier
			{ sem_special_name(); }
			TOK_PERIOD
	;
input_output_section:	TOK_INPUT_OUTPUT TOK_SECTION TOK_PERIOD
			file_control
	|
	;
file_control:	TOK_FILE_CONTROL TOK_PERIOD
			select_block
	|
	;

select_block:	select_statement select_block_pl
	;
select_block_pl:	select_block
	|
	;
select_statement:	TOK_SELECT optional_optional identifier
			TOK_ASSIGN optional_to identifier
			{ sem_select_begin(); }
			select_option_list
			{ sem_select_end(); }
			TOK_PERIOD
	;
select_option_list:	select_option select_option_list
	|
	;
select_option:	file_status_option
	|	access_mode_option
	|	organization_option
	;
file_status_option:	optional_file TOK_STATUS optional_is
			identifier { sem_file_status(); }
	;
access_mode_option:	TOK_ACCESS optional_mode optional_is access_mode
	;
access_mode:	TOK_SEQUENTIAL	{ sem_access_mode(COB_ACCESS_SEQUENTIAL); }
	|	TOK_RANDOM	{ sem_access_mode(COB_ACCESS_RANDOM); }
	|	TOK_DYNAMIC	{ sem_access_mode(COB_ACCESS_DYNAMIC); }
	;
organization_option:	TOK_ORGANIZATION optional_is organization_kind
	;
organization_kind:	TOK_SEQUENTIAL
			{ sem_organization(COB_ORG_SEQUENTIAL); }
	|		TOK_LINE TOK_SEQUENTIAL
			{ sem_organization(COB_ORG_LINE_SEQUENTIAL); }
	|		TOK_RELATIVE
			{ sem_organization(COB_ORG_RELATIVE); }
			relative_key_option
	|		TOK_INDEXED
			{ sem_organization(COB_ORG_INDEXED); }
			record_key_option
	;
relative_key_option:	TOK_RELATIVE optional_key optional_is
			identifier { sem_record_key(); }
	|
	;
record_key_option:	TOK_RECORD TOK_KEY optional_is
			identifier { sem_record_key(); }
	|
	;
data_division:	TOK_DATA TOK_DIVISION TOK_PERIOD
		data_section_list
	;
data_section_list:	data_section_entry data_section_list
	|
	;
data_section_entry:	file_section
	|		working_storage_section
	|		linkage_section
	|		communication_section
	|		report_section
	;
file_section:	TOK_FILE TOK_SECTION TOK_PERIOD
		file_desc_block
	;
file_desc_block:	file_desc_entry file_desc_block
	|
	;
file_desc_entry:	TOK_FD identifier
			file_label_entry
			file_name_entry
			{ sem_file_description(); }
			TOK_PERIOD
			file_record_desc
	;
file_label_entry:	TOK_LABEL TOK_RECORD optional_is file_label_type
	|
	;
file_label_type:	TOK_STANDARD
	|		TOK_OMITTED
	;
file_name_entry:	TOK_VALUE optional_prep optional_is
			file_name_string
	|		{ push_word(SE_IDENTIFIER, ""); }
	;
file_name_string:	identifier
	|		string
	;
optional_prep:	TOK_OF TOK_FILE_ID
	|
	;
file_record_desc:	file_record_level file_record_desc_pl
	;
file_record_desc_pl:	file_record_desc
	|
	;
file_record_level:	integer level_name { sem_file_record(); }
			picture TOK_PERIOD
			{ push_token(SE_NULL); sem_data_item(); }
	;

record_level:	integer
		level_name
		picture
		value_entry
		reclev_option_list
		TOK_PERIOD
		{ sem_data_item(); }
	;
reclev_option_list:	record_level_option
	|
	;
record_level_option:	usage_option
	|		sign_option
	|		sync_option
	|		justified_option
	;
usage_option:          TOK_USAGE optional_is pict_usage_args
	;
sign_option:	optional_sign optional_is sign_args
		sep_char_option { sem_not_implemented("SIGN IS LEADING/TRAILING"); }
	;
sign_args:		TOK_LEADING
	|		TOK_TRAILING
	;
sep_char_option:	TOK_SEPARATE optional_character
	|
	;

justified_option:	justified_just optional_right { sem_not_implemented("JUSTIFIED"); }
	;

justified_just:		TOK_JUSTIFIED
	|		TOK_JUST
	;

sync_option:		TOK_SYNC left_right_option
			{ sem_not_implemented("SYNCHRONIZED"); }
	;

left_right_option:	TOK_LEFT
	|		TOK_RIGHT
	|
	;
level_name:	identifier
	|	TOK_FILLER
		{ char name[32];
		  snprintf(name, sizeof name, "filler%03ld", filler_index++);
		  push_word(SE_IDENTIFIER, name);
		}
	;
picture:	TOK_PICTURE optional_is pic_text
	|	{ push_token(SE_NULL); }
	;

pict_usage_args:    TOK_BINARY
		    { sem_not_implemented("USAGE IS BINARY"); }
	|           TOK_COMPUTATIONAL
		    { sem_not_implemented("USAGE IS COMPUTATIONAL"); }
	|           TOK_COMP
		    { sem_not_implemented("USAGE IS COMP"); }
	|           TOK_DISPLAY
	|           TOK_INDEX
		    { sem_not_implemented("USAGE IS INDEX"); }
	|           TOK_PACKED_DECIMAL
		    { sem_not_implemented("USAGE IS PACKED-DECIMAL"); }
	;

value_entry:	TOK_VALUE optional_is value
	|	{ push_token(SE_NULL); }
	;
value:		integer
	|	float
	|	string
	|	identifier
	;

working_storage_section:	TOK_WORKING_STORAGE TOK_SECTION TOK_PERIOD
				record_entry_block
	;
record_entry_block:	record_level record_entry_block_pl
	;
record_entry_block_pl:	record_entry_block
	|
	;

linkage_section:	TOK_LINKAGE TOK_SECTION TOK_PERIOD
				record_entry_block
	;

communication_section:  TOK_COMMUNICATION TOK_SECTION TOK_PERIOD
			  { sem_not_implemented("COMMUNICATION SECTION"); }
	;

report_section:         TOK_REPORT TOK_SECTION TOK_PERIOD
			  { sem_not_implemented("REPORT SECTION"); }
	;

procedure_division:	TOK_PROCEDURE TOK_DIVISION using_options TOK_PERIOD
			{ sem_start_code(); }
			statement_list
			{ sem_end_code(); }
	;

statement_list:		statement statement_list
	|
	;
statement:	clause TOK_PERIOD
	|	TOK_PROCEDURE identifier TOK_PERIOD
		{ sem_paragraph(); }
	|	TOK_INITIALIZE initialize_args { sem_initialize(); } TOK_PERIOD
	|       TOK_REPLACE TOK_OFF { sem_not_implemented("REPLACE OFF"); } TOK_PERIOD
	|	TOK_READ identifier { sem_read(); }
		optional_word_record
		optional_at_end_clause
		{ sem_read_end(); }
		TOK_PERIOD
	|	identifier TOK_PERIOD { sem_paragraph(); }
	;

boolean_list:	boolean boolean_list_pl
	;

boolean_list_pl:	logic_connector { sem_connect(); } boolean_list
	|
	;

boolean:	optional_lparen expression optional_is boolean2
		optional_rparen { sem_condition(); }
	;

boolean2:           TOK_ALPHABETIC
		 { push_word(SE_CLASS, "alphabetic"); }
	|           TOK_ALPHABETIC_UPPER
		 { push_word(SE_CLASS, "alphabetic-upper"); }
	|           TOK_ALPHABETIC_LOWER
		 { push_word(SE_CLASS, "alphabetic-lower"); }
	|           relational
		      expression
	;

logic_connector:	TOK_AND
			{ push_word(SE_CONNECTOR, "and"); }
	|		TOK_OR
			{ push_word(SE_CONNECTOR, "or"); }
	;

relational:	TOK_GREATER optional_than
		{ push_word(SE_RELATION, ">"); }
	|	TOK_LESS optional_than
		{ push_word(SE_RELATION, "<"); }
	|	TOK_EQUAL optional_to
		{ push_word(SE_RELATION, "="); }
	|       TOK_GREATER_EQ
		{ push_word(SE_RELATION, ">="); }
	|       TOK_LESS_EQ
		{ push_word(SE_RELATION, "<="); }
	|	TOK_NOT reverse_relational
	;

reverse_relational:	TOK_GREATER optional_than
		{ push_word(SE_RELATION, "<="); }
	|	TOK_LESS optional_than
		{ push_word(SE_RELATION, ">="); }
	|	TOK_EQUAL optional_to
		{ push_word(SE_RELATION, "<>"); }
	|       TOK_GREATER_EQ
		{ push_word(SE_RELATION, "<"); }
	|       TOK_LESS_EQ
		{ push_word(SE_RELATION, ">"); }
	;

clause:		TOK_ACCEPT id_list accept_option { sem_accept(); }
	|	TOK_DISPLAY display_args no_advancing_option upon_option { sem_display(); }
	|	TOK_MOVE expression TOK_TO id_list { sem_move(); }
	|	TOK_ADD expression TOK_TO operand_list giving_option
		{ sem_arithmetic(false, OP_ADD); }
	|	TOK_SUBTRACT expression TOK_FROM operand_list giving_option
		{ sem_arithmetic(false, OP_SUBTRACT); }
	|	TOK_MULTIPLY expression TOK_BY operand_list giving_option
		{ sem_arithmetic(false, OP_MULTIPLY); }
	|	TOK_DIVIDE expression divide_operands round_option
		{ sem_divide(); }
		size_error_option
		{ sem_divide_end(); }
	|	TOK_COMPUTE { push_token(SE_MARK); }
		identifier round_option TOK_EQUAL
		{ push_operator(OP_EQUAL); }
		compute_expr_list
		{ sem_compute(); }
	|	TOK_GO TOK_TO identifier { sem_goto(); }
	|	TOK_PERFORM identifier perform_options { sem_perform(); }
	|	TOK_OPEN open_list
	|	TOK_CLOSE id_list close_options { sem_close(); }
	|	TOK_WRITE identifier write_from_clause { sem_write(false); }
	|	TOK_REWRITE identifier write_from_clause { sem_write(true); }
	|       TOK_CALL call_list using_options { sem_call(); }
	|	TOK_STOP TOK_RUN { sem_stop_run(); }
	|       TOK_EXIT TOK_PROGRAM { sem_stop_run(); }
	|	TOK_IF { sem_if_begin(); } boolean_list { sem_if_condition(); } if_args { sem_if_end(); }
	;

optional_at_end_clause:	TOK_AT TOK_END compound_clause
	|
	;

compound_clause:	clause_list
	;
clause_list:	clause clause_list_pl
	;
clause_list_pl:	clause_list
	|
	;

expression:	identifier
	|	integer
	|	float
	|	string
	;

accept_option:  TOK_FROM from_arg
	| 	{ sem_accept_source(ACCEPT_CONSOLE); }
	;

from_arg:       TOK_DATE { sem_accept_source(ACCEPT_DATE); }
	|       TOK_DAY { sem_accept_source(ACCEPT_DAY); }
	|       TOK_DAY_OF_WEEK { sem_accept_source(ACCEPT_WEEKDAY); }
	|       TOK_TIME { sem_accept_source(ACCEPT_TIME); }
	|	TOK_CONSOLE { sem_accept_source(ACCEPT_CONSOLE); }
	;

display_args:	{ push_token(SE_MARK); } optional_all display_args_marked
	;

display_args_marked:	display_arg display_args_pl
	;
display_args_pl: optional_comma	display_args_marked
	|
	;
display_arg:	identifier
	|	string
	|	integer
	|	float
	|       TOK_QUOTE { push_word(SE_QUOTE, "\""); }
	;

upon_option:	TOK_UPON identifier { sem_display_upon(); }
	|	{ sem_display_upon_console(); }
	;

no_advancing_option:	TOK_WITH TOK_NO TOK_ADVANCING { sem_display_no_advancing(); }
	|
	;

/* DIVIDE a INTO b ... [GIVING c] or DIVIDE a BY b GIVING c: what is
 * divided and by what (sem_divide_operands). */
divide_operands:	TOK_INTO operand_list giving_option { sem_divide_operands(false); }
	|		TOK_BY expression giving_option { sem_divide_operands(true); }
	;

giving_option:	TOK_GIVING identifier
	|	{ push_token(SE_NULL); }
	;

round_option:	TOK_ROUNDED { sem_rounded(); }
	|
	;

size_error_option:	TOK_ON TOK_SIZE TOK_ERROR compound_clause
	|
	;

perform_options:	times_option varying_option
	;
times_option:	integer TOK_TIMES
	|	{ push_token(SE_NULL); }
	;
varying_option:		TOK_VARYING loop_condition after_list
	|
	;
after_list:	TOK_AFTER loop_condition after_list
	|
	;
loop_condition:	{ sem_loop_begin(); }
		identifier
		TOK_FROM loop_iterator
		{ sem_loop_init(); }
		loop_condition_part2
	;
loop_condition_part2: 	TOK_TO loop_iterator
			{ sem_loop_to(); }
			by_option
			{ sem_loop_step(); }
	|	by_option
		loop_condition_part3
		{ sem_loop_step(); }
	;
loop_condition_part3: 	TOK_WHILE boolean_list
	|		TOK_UNTIL { sem_loop_until(); } boolean_list
	;
by_option:	TOK_BY loop_iterator
	|	{ push_text(SE_INTEGER, "1", 1); }
	;
loop_iterator:	identifier
	|	integer
	;

compute_expr_list:	compute_expr compute_expr_list_pl
	|		compute_term
	;
compute_expr_list_pl:	compute_expr_list
	|
	;
compute_expr:	compute_term compute_operator
	|	compute_operator
	;
compute_term:	identifier
	|	integer
	|	float
	;
compute_operator:	TOK_PLUS
			{ push_operator(OP_ADD); }
	|		TOK_MINUS
			{ push_operator(OP_SUBTRACT); }
	|		TOK_ASTERISK
			{ push_operator(OP_MULTIPLY); }
	|		TOK_SLASH
			{ push_operator(OP_DIVIDE); }
	|		TOK_LPAREN
			{ push_operator(OP_LPAREN); }
	|		TOK_RPAREN
			{ push_operator(OP_RPAREN); }
	;

open_list:	open_entry open_list_pl
	;
open_list_pl:	open_list
	|
	;
open_entry:	TOK_INPUT id_list open_options { sem_open(COB_OPEN_INPUT); }
	|	TOK_OUTPUT id_list open_options { sem_open(COB_OPEN_OUTPUT); }
	|	TOK_EXTEND id_list open_options { sem_open(COB_OPEN_EXTEND); }
	|	TOK_I_O id_list open_options { sem_open(COB_OPEN_IO); }
	;

open_options:	TOK_REVERSED
	|	TOK_WITH TOK_NO TOK_REWIND
	|
	;

close_options:	TOK_UNIT close_method
	|	TOK_REEL close_method
	|	TOK_WITH TOK_LOCK
	|
	;

close_method:	TOK_FOR TOK_REMOVAL
	|	TOK_WITH TOK_NO TOK_REWIND
	;

write_from_clause:	TOK_FROM identifier
	|	{ push_word(SE_IDENTIFIER, ""); }
	;

call_list:     string
	 |     identifier
	 ;

using_options: TOK_USING optional_by using_by id_list
	|	{ push_token(SE_MARK); }
	;
using_by:      TOK_REFERENCE { sem_call_by_content(false); }
	|      TOK_CONTENT { sem_call_by_content(true); }
	|	{ sem_call_by_content(false); }
	;

if_args:	optional_then compound_clause optional_elsif_list optional_else
	;
optional_else:	TOK_ELSE { sem_else(); } compound_clause
	|
	;
optional_elsif_list:	elsif_list
	|
	;
elsif_list:	TOK_ELSIF elsif_clause elsif_list_pl
	;
elsif_list_pl:	elsif_list
	|
	;
elsif_clause:	{ sem_elsif_begin(); } boolean_list { sem_if_condition(); }
			compound_clause
	;


initialize_args:	id_list replace_option
	;
replace_option:		TOK_REPLACING { cob_error("INITIALIZE ... REPLACING is not supported"); } replace_next
	|
	;
replace_next:		replace_what optional_data TOK_BY value replace_next_pl
	;
replace_next_pl:	optional_comma replace_next
	|
	;

replace_what:	TOK_ALPHABETIC
	|	TOK_ALPHANUMERIC
	|	TOK_NUMERIC
	|	TOK_ALPHANUMERIC_EDITED
	|	TOK_NUMERIC_EDITED
	;

id_list:	{ push_token(SE_MARK); } id_list_marked
	;
/* The second operands of ADD, SUBTRACT, MULTIPLY and DIVIDE INTO: data
 * items, or literals too with GIVING (checked by sem_arithmetic). */
operand_list:	{ push_token(SE_MARK); } operand_list_marked
	;
operand_list_marked: expression operand_list_pl
	;
operand_list_pl:	TOK_COMMA operand_list_marked
	|
	;
id_list_marked: identifier id_list_pl
	;
id_list_pl:	TOK_COMMA id_list_marked
	|
	;

optional_is:		TOK_IS
	|		TOK_ARE
	|
	;
optional_comma:		TOK_COMMA
	|
	;
optional_word_record:	TOK_RECORD
	|
	;
optional_to:            TOK_TO
	|
	;
optional_all:           TOK_ALL
	|
	;
optional_than:          TOK_THAN
	|
	;
optional_then:          TOK_THEN
	|
	;
optional_optional:      TOK_OPTIONAL
	|
	;
optional_by:            TOK_BY
	|
	;
optional_mode:          TOK_MODE
	|
	;
optional_file:          TOK_FILE
	|
	;
optional_key:           TOK_KEY
	|
	;
optional_sign:		TOK_SIGN
	|
	;
optional_character:	TOK_CHARACTER
	|
	;
optional_size:		TOK_SIZE
	|
	;
optional_program:	TOK_PROGRAM
	|
	;
optional_with:		TOK_WITH
	|
	;
optional_right:		TOK_RIGHT
	|
	;
optional_data:		TOK_DATA
	|
	;
optional_lparen:	TOK_LPAREN { sem_condition_open(); }
	|
	;
optional_rparen:	TOK_RPAREN { sem_condition_close(); }
	|
	;

identifier:	TOK_IDENTIFIER { push_token(SE_IDENTIFIER); }
	;
pic_text:	TOK_PIC_TEXT { push_token(SE_PICTURE); }
	;
string:		TOK_STRING { push_token(SE_STRING); }
	;
integer:	TOK_INTEGER { push_token(SE_INTEGER); }
	;
float:		TOK_FLOAT { push_token(SE_FLOAT); }
	;
%%

/* The scanner's last token as written (flex's yytext): scanner_text holds
 * only the tokens that carry a value. */
extern char *yytext;

static void yyerror(const char *message)
{
    if (yytext[0])
        cob_error("%s near '%s'", message, yytext);
    else
        cob_error("%s at the end of the file", message);
}
