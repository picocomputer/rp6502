/*****************************************************************************\
|                      Copyright (C) 2021-2023 Luke Wren                      |
|                     SPDX-License-Identifier: Apache-2.0                     |
\*****************************************************************************/

`default_nettype none

module hazard3_decode #(
`include "hazard3_config.vh"
,
`include "hazard3_width_const.vh"
) (
	input  wire                 clk,
	input  wire                 rst_n,

	input  wire [31:0]          fd_cir,
	input  wire [1:0]           fd_cir_err,
	input  wire [1:0]           fd_cir_predbranch,
	input  wire [1:0]           fd_cir_vld,
	input  wire                 fd_cir_is_32bit,
	input  wire                 fd_cir_invalid_16bit,
	input  wire                 fd_cir_is_uop,
	input  wire                 fd_cir_uop_nonfinal,
	input  wire                 fd_cir_uop_no_pc_update,
	input  wire                 fd_cir_uop_atomic,

	output wire [1:0]           df_cir_use,
	output wire [1:0]           df_cir_use_go, // rp6502: df_cir_use if X does not stall
	output wire                 df_cir_flush_behind,

	output wire                 df_uop_stall,
	output wire                 df_uop_clear,
	output wire                 df_lspair_phase_next,

	output wire [W_ADDR-1:0]    d_pc,

	input  wire                 debug_mode,
	input  wire                 m_mode,
	input  wire                 trap_wfi,

	input  wire [W_ADDR-1:0]    debug_dpc_wdata,
	input  wire                 debug_dpc_wen,
	output wire [W_ADDR-1:0]    debug_dpc_rdata,

	output wire                 d_starved,
	input  wire                 x_stall,
	input  wire                 f_jump_now,
	input  wire [W_ADDR-1:0]    f_jump_target,
	input  wire                 x_jump_not_except,
	input  wire [W_ADDR-1:0]    d_btb_target_addr,

	output reg  [W_DATA-1:0]    d_imm,
	output reg  [W_REGADDR-1:0] d_rs1,
	output reg  [W_REGADDR-1:0] d_rs2,
	output reg  [W_REGADDR-1:0] d_rd,
	output reg  [2:0]           d_funct3_32b,
	output reg  [6:0]           d_funct7_32b,
	output reg  [W_ALUSRC-1:0]  d_alusrc_a,
	output reg  [W_ALUSRC-1:0]  d_alusrc_b,
	output reg  [W_ALUOP-1:0]   d_aluop,
	output reg  [W_MEMOP-1:0]   d_memop,
	output reg  [W_MULOP-1:0]   d_mulop,
	output reg                  d_csr_ren,
	output reg                  d_csr_wen,
	output reg  [1:0]           d_csr_wtype,
	output reg                  d_csr_w_imm,
	output reg  [W_BCOND-1:0]   d_branchcond,
	output reg  [W_ADDR-1:0]    d_addr_offs,
	output reg                  d_addr_is_regoffs,
	output reg  [W_EXCEPT-1:0]  d_except,
	output reg                  d_sleep_wfi,
	output reg                  d_sleep_block,
	output reg                  d_sleep_unblock,
	output wire                 d_no_pc_increment,
	output wire                 d_uninterruptible,
	output wire [W_ADDR-1:0]    d_lspair_offset,
	output reg                  d_fence_i,
	output reg                  d_fence_d
);

`include "rv_opcodes.vh"
`include "hazard3_ops.vh"

localparam HAVE_CSR = CSR_M_MANDATORY || CSR_M_TRAP || CSR_COUNTER;

// ----------------------------------------------------------------------------

wire [31:0] d_instr = fd_cir | {
	30'd0, {2{~|EXTENSION_C}}
};

reg  d_invalid_32bit;
wire d_invalid = fd_cir_invalid_16bit || d_invalid_32bit;

assign d_uninterruptible = |EXTENSION_ZCMP && fd_cir_uop_atomic;

`ifdef HAZARD3_ASSERTIONS
always @ (posedge clk) if (rst_n) begin
	assert(!(d_invalid && fd_cir_is_uop));
	assert(!(d_invalid && fd_cir_uop_atomic));
end
`endif

wire d_lspair_nonfinal;
// Signal to null the mepc offset when taking an exception on this
// instruction (because uops in a sequence *which can except*, so excluding
// the final sp adjust on popret/popretz, will all have the same PC as the
// next uop, which will be in stage 2 when they take their exception)
assign d_no_pc_increment = fd_cir_uop_nonfinal || d_lspair_nonfinal;

assign df_uop_stall = x_stall || d_starved;

// Note !df_cir_flush_behind because the jump in cm.popret/popretz is the
// *penultimate* instruction: we execute the stack adjustment in the fetch
// bubble to save a cycle, still need to finish the uop sequence.
//
// The sp adjust cannot generate an exception (it's an `add` with the same
// PMP.X and breakpoint comparison results as earlier uops) and interrupts are
// suppressed for this part of the sequence.
assign df_uop_clear = f_jump_now && !df_cir_flush_behind;

// Decode various immediate formats
wire [31:0] d_imm_i = {{21{d_instr[31]}}, d_instr[30:20]};
wire [31:0] d_imm_s = {{21{d_instr[31]}}, d_instr[30:25], d_instr[11:7]};
wire [31:0] d_imm_b = {{20{d_instr[31]}}, d_instr[7], d_instr[30:25], d_instr[11:8], 1'b0};
wire [31:0] d_imm_u = {d_instr[31:12], {12{1'b0}}};
wire [31:0] d_imm_j = {{12{d_instr[31]}}, d_instr[19:12], d_instr[20], d_instr[30:21], 1'b0};

// ----------------------------------------------------------------------------
// PC/CIR control

// Must not flag bus error for a valid 16-bit instruction *followed by* an
// error, because instruction fetch errors are speculative, and can be
// flushed by e.g. a branch instruction. Note the 16 LSBs must be valid for
// us to know an instruction's size.
wire d_except_instr_bus_fault = fd_cir_vld > 2'd0 && fd_cir_err[0] ||
	fd_cir_vld > 2'd1 && fd_cir_is_32bit && fd_cir_err[1];

assign d_starved = ~|fd_cir_vld || fd_cir_vld[0] && fd_cir_is_32bit;

wire d_stall = x_stall || d_starved || fd_cir_uop_nonfinal || d_lspair_nonfinal;

// rp6502: df_cir_use_go is df_cir_use as it is when X does not stall. It
// does not depend on x_stall, so the frontend's register number predecode,
// which uses it, does not wait for x_stall.
assign df_cir_use_go =
	d_starved || fd_cir_uop_nonfinal || d_lspair_nonfinal ? 2'h0 :
	fd_cir_is_32bit ? 2'h2 : 2'h1;

assign df_cir_use = x_stall ? 2'h0 : df_cir_use_go;

// CIR Locking is required if we successfully assert a jump request, but
// decode is stalled. It is not possible to gate the jump request if the
// stall depends on bus stall (as this would create a through-path from bus
// stall to bus request) so instead we instruct the frontend to preserve the
// stalled instruction when flushing, and fill in behind it.
//
// Once the stall clears, the stalled instruction can execute its remaining
// side effects e.g. writing a link value to the register file.
wire jump_caused_by_d = f_jump_now && x_jump_not_except;
wire assert_cir_lock = jump_caused_by_d && d_stall;

// CIR lock ends naturally when an instruction (not just uop) graduates to the
// next stage:
wire finished_cir_lock = !d_stall;

// CIR lock can meet an untimely end due to trap entry. One way to reach this
// is a dphase load fault on the final load in a cm.popret: here the `ret`
// issues a fetch address while stalled on the first dphase cycle, then is
// flushed by trap on second cycle.
wire deassert_cir_lock = finished_cir_lock || (f_jump_now && !x_jump_not_except);

reg cir_lock_prev;
wire cir_lock = (cir_lock_prev && !deassert_cir_lock) || assert_cir_lock;
assign df_cir_flush_behind = assert_cir_lock && !cir_lock_prev;

always @ (posedge clk or negedge rst_n) begin
	if (!rst_n) begin
		cir_lock_prev <= 1'b0;
	end else begin
		cir_lock_prev <= cir_lock;
	end
end

reg  [W_ADDR-1:0] pc;
wire [W_ADDR-1:0] pc_seq_next = pc + (
	|EXTENSION_ZCMP && fd_cir_is_uop && fd_cir_uop_no_pc_update ? 32'd0 :
	fd_cir_is_32bit                                             ? 32'd4 : 32'd2
);

assign d_pc = pc;
assign debug_dpc_rdata = pc;

// Frontend should mark the whole instruction, and nothing but the
// instruction, as a predicted branch. This goes wrong when we execute the
// address containing the predicted branch twice with different 16-bit
// alignments (!). We need to issue a branch-to-self to get back on a linear
// path, otherwise PC and CIR will diverge and we will misexecute.
wire partial_predicted_branch = !d_starved &&
	|BRANCH_PREDICTOR && fd_cir_is_32bit && ^fd_cir_predbranch;

wire predicted_branch = |BRANCH_PREDICTOR && fd_cir_predbranch[0];

// Generally locking takes place on a stalled jump/branch, which may need the
// original PC available to produce a link address when it unstalls. An
// exception to this is jumps in micro-op sequences: in this case the jump is
// the penultimate instruction in the sequence (ret before addi sp) and we
// need to capture the pc mid-uop-sequence.
wire hold_pc_on_cir_lock = assert_cir_lock && !(fd_cir_is_uop && !fd_cir_uop_no_pc_update && !x_stall);
wire update_pc_on_cir_unlock = cir_lock_prev && finished_cir_lock && !fd_cir_uop_no_pc_update;

always @ (posedge clk or negedge rst_n) begin
	if (!rst_n) begin
		pc <= RESET_VECTOR;
	end else begin
		if (debug_dpc_wen) begin
			pc <= debug_dpc_wdata;
		end else if (debug_mode) begin
			pc <= pc;
		end else if ((f_jump_now && !hold_pc_on_cir_lock) || update_pc_on_cir_unlock) begin
			pc <= f_jump_target;
		end else if (!f_jump_now && fd_cir_uop_nonfinal && !fd_cir_uop_no_pc_update && !x_stall) begin
			// End of previously stalled jr uop in cm.popret and cm.popretz:
			// safe to update PC as next instruction (addi sp) cannot trap.
			pc <= f_jump_target;
		end else if (!d_stall && !cir_lock) begin
			// If this instruction is a predicted-taken branch (and has not
			// generated a mispredict recovery jump) then set PC to the
			// prediction target instead of the sequentially next PC
			pc <= predicted_branch ? d_btb_target_addr : pc_seq_next;
		end
	end
end

`ifdef HAZARD3_ASSERTIONS
always @ (posedge clk) if (rst_n) begin
	if (~|fd_cir_vld)            assert(!fd_cir_is_uop);
	if (fd_cir_uop_no_pc_update) assert(fd_cir_is_uop);
	if (fd_cir_uop_nonfinal)     assert(fd_cir_is_uop);
	if ($past(df_uop_clear))     assert(!fd_cir_is_uop);
	// Important to avoid spurious PC updates following a trap on the final
	// load of a cm.popret:
	if ($past(df_uop_clear))     assert(!fd_cir_uop_no_pc_update);
end
`endif

wire [W_ADDR-1:0] branch_offs =
	!fd_cir_is_32bit && predicted_branch ? 32'd2 :
	 fd_cir_is_32bit && predicted_branch ? 32'd4 : d_imm_b;

always @ (*) begin
	casez ({|EXTENSION_A, d_instr[6:2]})
	{1'bz, 5'b11011}: d_addr_offs = d_imm_j      ; // JAL
	{1'bz, 5'b11000}: d_addr_offs = branch_offs  ; // Branches
	{1'bz, 5'b01000}: d_addr_offs = d_imm_s      ; // Store
	{1'bz, 5'b11001}: d_addr_offs = d_imm_i      ; // JALR
	{1'bz, 5'b00000}: d_addr_offs = d_imm_i      ; // Loads
	{1'b1, 5'b01011}: d_addr_offs = 32'h0000_0000; // Atomics
	default:          d_addr_offs = 32'hxxxx_xxxx;
	endcase
	if (partial_predicted_branch) begin
		d_addr_offs = 32'h0000_0000;
	end
end

// ----------------------------------------------------------------------------
// Track phase of load/store pair instructions (Zilsd and Zclsd)

// This could be shared with uop_ctr (for Zcmp) but the two are fundamentally
// different: Zcmp has 16-bit instructions which expand to sequences of
// 32-bit, whereas Zilsd has multi-phase 32-bit instructions and Zclsd has
// direct 16-bit aliases of those instructions. Therefore it's cleaner to
// separate the phasing from the decompression for Zilsd/Zclsd.

wire d_lspair_phase;

// Reorder accesses to avoid clobbering rs1 (base) in first half of load:
wire d_lspair_reg_sel = d_lspair_phase == d_instr[15];

generate
if (EXTENSION_ZILSD) begin: have_lspair_reg_sel
	reg d_lspair_phase_r;
	assign d_lspair_phase = d_lspair_phase_r;
	reg instr_is_lspair;
	always @ (*) begin
		casez ({d_invalid || d_starved, d_instr})
			{1'b0, `RVOPC_LD}: instr_is_lspair = 1'b1;
			{1'b0, `RVOPC_SD}: instr_is_lspair = 1'b1;
			default:           instr_is_lspair = 1'b0;
		endcase
	end

	always @ (posedge clk or negedge rst_n) begin
		if (!rst_n) begin
			d_lspair_phase_r <= 1'b0;
		end else begin
			d_lspair_phase_r <= df_lspair_phase_next;
		end
	end

	assign df_lspair_phase_next =
		!d_stall || f_jump_now      ? 1'b0 :
		instr_is_lspair && !x_stall ? 1'b1 : d_lspair_phase_r;

	assign d_lspair_nonfinal = instr_is_lspair && !d_lspair_phase_r;

	assign d_lspair_offset = {
		29'h0,
		d_lspair_reg_sel && instr_is_lspair,
		2'h0
	};

end else begin: no_lspair_reg_sel

	assign d_lspair_phase = 1'b0;
	assign df_lspair_phase_next = 1'b0;
	assign d_lspair_nonfinal = 1'b0;
	assign d_lspair_offset = 32'd0;

end
endgenerate

// ----------------------------------------------------------------------------
// Decode X controls

localparam X0 = {W_REGADDR{1'b0}};

// First decode the instruction bits, based on available extensions and
// privilege state, without gating in any stall/exception signals.
reg  [W_REGADDR-1:0] raw_rs1;
reg  [W_REGADDR-1:0] raw_rs2;
reg  [W_REGADDR-1:0] raw_rd;
reg  [W_DATA-1:0]    raw_imm;
reg  [W_ALUSRC-1:0]  raw_alusrc_a;
reg  [W_ALUSRC-1:0]  raw_alusrc_b;
reg  [W_ALUOP-1:0]   raw_aluop;
reg  [W_MEMOP-1:0]   raw_memop;
reg  [W_MULOP-1:0]   raw_mulop;
reg                  raw_csr_ren;
reg                  raw_csr_wen;
reg  [1:0]           raw_csr_wtype;
reg                  raw_csr_w_imm;
reg  [W_BCOND-1:0]   raw_branchcond;
reg                  raw_addr_is_regoffs;
reg  [W_EXCEPT-1:0]  raw_except;
reg                  raw_sleep_wfi;
reg                  raw_sleep_block;
reg                  raw_sleep_unblock;
reg                  raw_fence_i;
reg                  raw_fence_d;

// rp6502: decode by major opcode, each group checking its own funct fields,
// in place of upstream's casez over every instruction. Quartus builds that
// casez as a priority chain, and d_invalid_32bit, its default, came at the
// end of it, on the path through the load-use stall to the bus. Every output
// is upstream's for every instruction, for the extensions decoded here.
generate
if (|EXTENSION_E || |EXTENSION_ZBA || |EXTENSION_ZBB || |EXTENSION_ZBC ||
	|EXTENSION_ZBKB || |EXTENSION_ZBKX || |EXTENSION_ZBS || |EXTENSION_ZILSD ||
	|EXTENSION_XH3BEXTM || |EXTENSION_XH3POWER) begin: rp6502_decode_ext
	initial $fatal("%m: rp6502 decode has no E, Zb*, Zilsd, Xh3bextm or Xh3power");
end
endgenerate

wire [4:0] d_opc     = d_instr[6:2];
wire [2:0] d_f3      = d_instr[14:12];
wire       d_f7_0    = d_instr[31:25] == 7'b0000000;
wire       d_f7_20   = d_instr[31:25] == 7'b0100000;
wire       d_f7_01   = d_instr[31:25] == 7'b0000001;
wire       d_no_regs = ~|{d_instr[19:15], d_instr[11:7]};
wire       d_jump_invalid = DEBUG_SUPPORT && debug_mode;

// The ALU op of OP and OP-IMM by funct3; funct7 picks SRA over SRL.
reg [W_ALUOP-1:0] d_aluop_f3;
always @ (*) begin
	case (d_f3)
	3'b000:  d_aluop_f3 = ALUOP_ADD;
	3'b001:  d_aluop_f3 = ALUOP_SLL;
	3'b010:  d_aluop_f3 = ALUOP_LT;
	3'b011:  d_aluop_f3 = ALUOP_LTU;
	3'b100:  d_aluop_f3 = ALUOP_XOR;
	3'b101:  d_aluop_f3 = d_instr[30] ? ALUOP_SRA : ALUOP_SRL;
	3'b110:  d_aluop_f3 = ALUOP_OR;
	default: d_aluop_f3 = ALUOP_AND;
	endcase
end

// The AMOs by funct5: which are valid, and their ALU op. LR.W needs rs2 = 0.
reg               d_amo_ok;
reg [W_ALUOP-1:0] d_amo_aluop;
always @ (*) begin
	d_amo_ok = 1'b1;
	case (d_instr[31:27])
	5'b00010: begin d_amo_aluop = ALUOP_ADD; d_amo_ok = ~|d_instr[24:20]; end // LR.W
	5'b00011: d_amo_aluop = ALUOP_ADD;  // SC.W
	5'b00001: d_amo_aluop = ALUOP_RS2;  // AMOSWAP.W
	5'b00000: d_amo_aluop = ALUOP_ADD;
	5'b00100: d_amo_aluop = ALUOP_XOR;
	5'b01100: d_amo_aluop = ALUOP_AND;
	5'b01000: d_amo_aluop = ALUOP_OR;
	5'b10000: d_amo_aluop = ALUOP_MIN;
	5'b10100: d_amo_aluop = ALUOP_MAX;
	5'b11000: d_amo_aluop = ALUOP_MINU;
	5'b11100: d_amo_aluop = ALUOP_MAXU;
	default:  begin d_amo_aluop = ALUOP_ADD; d_amo_ok = 1'b0; end
	endcase
end

always @ (*) begin
	// Assign some defaults
	raw_rs1 = d_instr[19:15];
	raw_rs2 = d_instr[24:20];
	raw_rd  = d_instr[11: 7];
	raw_imm = d_imm_i;
	raw_alusrc_a = ALUSRCA_RS1;
	raw_alusrc_b = ALUSRCB_RS2;
	raw_aluop = ALUOP_ADD;
	raw_memop = MEMOP_NONE;
	raw_mulop = M_OP_MUL;
	raw_csr_ren = 1'b0;
	raw_csr_wen = 1'b0;
	raw_csr_wtype = CSR_WTYPE_W;
	raw_csr_w_imm = 1'b0;
	raw_branchcond = BCOND_NEVER;
	raw_addr_is_regoffs = 1'b0;
	raw_except = EXCEPT_NONE;
	raw_sleep_wfi = 1'b0;
	raw_sleep_block = 1'b0;
	raw_sleep_unblock = 1'b0;
	raw_fence_i = 1'b0;
	raw_fence_d = 1'b0;
	// Note this funct3/funct7 are valid only for 32-bit instructions. They
	// are useful for clusters of related ALU ops, such as sh*add, clmul.
	d_funct3_32b = fd_cir[14:12];
	d_funct7_32b = fd_cir[31:25];

	// Anything not matched below is invalid, with the defaults above.
	d_invalid_32bit = 1'b1;

	if (&d_instr[1:0]) case (d_opc)
	5'b11000: if (d_f3[2:1] != 2'b01) begin // BEQ BNE BLT BGE BLTU BGEU
		d_invalid_32bit = d_jump_invalid;
		raw_rd = X0;
		raw_aluop = !d_f3[2] ? ALUOP_SUB : d_f3[1] ? ALUOP_LTU : ALUOP_LT;
		raw_branchcond = d_f3[2] ^ d_f3[0] ? BCOND_NZERO : BCOND_ZERO;
	end
	5'b11001: if (d_f3 == 3'b000) begin // JALR
		d_invalid_32bit = d_jump_invalid;
		raw_branchcond = BCOND_ALWAYS; raw_addr_is_regoffs = 1'b1;
		raw_rs2 = X0; raw_aluop = ALUOP_ADD; raw_alusrc_a = ALUSRCA_PC; raw_alusrc_b = ALUSRCB_IMM; raw_imm = fd_cir_is_32bit ? 32'd4 : 32'd2;
	end
	5'b11011: begin // JAL
		d_invalid_32bit = d_jump_invalid;
		raw_branchcond = BCOND_ALWAYS; raw_rs1 = X0;
		raw_rs2 = X0; raw_aluop = ALUOP_ADD; raw_alusrc_a = ALUSRCA_PC; raw_alusrc_b = ALUSRCB_IMM; raw_imm = fd_cir_is_32bit ? 32'd4 : 32'd2;
	end
	5'b01101: begin // LUI
		d_invalid_32bit = 1'b0;
		raw_aluop = ALUOP_RS2; raw_imm = d_imm_u; raw_alusrc_b = ALUSRCB_IMM; raw_rs2 = X0; raw_rs1 = X0;
	end
	5'b00101: begin // AUIPC
		d_invalid_32bit = d_jump_invalid;
		raw_aluop = ALUOP_ADD; raw_imm = d_imm_u; raw_alusrc_b = ALUSRCB_IMM; raw_rs2 = X0; raw_alusrc_a = ALUSRCA_PC; raw_rs1 = X0;
	end
	5'b00100: if (d_f3 == 3'b001 ? d_f7_0 : d_f3 == 3'b101 ? d_f7_0 || d_f7_20 : 1'b1) begin // OP-IMM
		d_invalid_32bit = 1'b0;
		raw_aluop = d_aluop_f3; raw_imm = d_imm_i; raw_alusrc_b = ALUSRCB_IMM; raw_rs2 = X0;
	end
	5'b01100: begin // OP
		if (d_f7_0) begin
			d_invalid_32bit = 1'b0;
			raw_aluop = d_aluop_f3;
		end else if (d_f7_20 && (d_f3 == 3'b000 || d_f3 == 3'b101)) begin
			d_invalid_32bit = 1'b0;
			raw_aluop = d_f3[2] ? ALUOP_SRA : ALUOP_SUB;
		end else if (d_f7_01 && |EXTENSION_M) begin
			d_invalid_32bit = 1'b0;
			raw_aluop = ALUOP_MULDIV; raw_mulop = d_f3;
		end
	end
	5'b00000: if (d_f3 != 3'b011 && d_f3 != 3'b110 && d_f3 != 3'b111) begin // Loads
		d_invalid_32bit = 1'b0;
		raw_addr_is_regoffs = 1'b1; raw_rs2 = X0;
		case (d_f3)
		3'b000:  raw_memop = MEMOP_LB;
		3'b001:  raw_memop = MEMOP_LH;
		3'b010:  raw_memop = MEMOP_LW;
		3'b100:  raw_memop = MEMOP_LBU;
		default: raw_memop = MEMOP_LHU;
		endcase
	end
	5'b01000: if (!d_f3[2] && d_f3[1:0] != 2'b11) begin // Stores
		d_invalid_32bit = 1'b0;
		raw_addr_is_regoffs = 1'b1; raw_aluop = ALUOP_RS2; raw_rd = X0;
		raw_memop = d_f3[1] ? MEMOP_SW : d_f3[0] ? MEMOP_SH : MEMOP_SB;
	end
	5'b01011: if (|EXTENSION_A && d_f3 == 3'b010 && d_amo_ok) begin // Atomics
		d_invalid_32bit = 1'b0;
		raw_addr_is_regoffs = 1'b1;
		if (d_instr[31:27] == 5'b00010) begin
			raw_memop = MEMOP_LR_W; raw_rs2 = X0;
		end else if (d_instr[31:27] == 5'b00011) begin
			raw_memop = MEMOP_SC_W; raw_aluop = ALUOP_RS2;
		end else begin
			raw_memop = MEMOP_AMO; raw_aluop = d_amo_aluop;
		end
	end
	5'b00011: begin // FENCE, FENCE.I
		if (d_f3 == 3'b000 && d_no_regs) begin
			d_invalid_32bit = 1'b0;
			raw_rs2 = X0; raw_fence_d = 1'b1; // Note rs1/rd are zero in instruction
		end else if (|EXTENSION_ZIFENCEI && d_instr[31:7] == 25'h20) begin
			d_invalid_32bit = 1'b0;
			raw_except = debug_mode ? EXCEPT_NONE : EXCEPT_REFETCH; raw_fence_i = 1'b1;
		end
	end
	5'b11100: if (HAVE_CSR) begin
		if (d_f3[1:0] != 2'b00) begin // CSRRW CSRRS CSRRC CSRRWI CSRRSI CSRRCI
			d_invalid_32bit = 1'b0;
			raw_rs2 = X0; raw_imm = d_imm_i;
			raw_csr_wen = d_f3[1:0] == 2'b01 ? 1'b1 : |raw_rs1;
			raw_csr_ren = d_f3[1:0] == 2'b01 ? |raw_rd : 1'b1;
			raw_csr_wtype = d_f3[1:0] == 2'b01 ? CSR_WTYPE_W :
			                d_f3[1:0] == 2'b10 ? CSR_WTYPE_S : CSR_WTYPE_C;
			raw_csr_w_imm = d_f3[2];
		end else if (d_f3 == 3'b000 && d_no_regs) begin
			case (d_instr[31:20])
			12'h000: begin d_invalid_32bit = 1'b0; raw_except = m_mode || !U_MODE ? EXCEPT_ECALL_M : EXCEPT_ECALL_U; end // ECALL
			12'h001: begin d_invalid_32bit = 1'b0; raw_except = EXCEPT_EBREAK; end // EBREAK
			12'h302: if (m_mode)    begin d_invalid_32bit = 1'b0; raw_except = EXCEPT_MRET; end // MRET
			12'h105: if (!trap_wfi) begin d_invalid_32bit = 1'b0; raw_sleep_wfi = 1'b1; end // WFI
			default: ;
			endcase
			if (!d_invalid_32bit) begin
				raw_rs2 = X0; raw_rs1 = X0; raw_rd = X0;
			end
		end
	end
	default: ;
	endcase
end

// Then gate key signals based on CIR fullness, fetch faults etc. The split
// helps to avoid an event scheduling feedback loop that makes simulators
// unhappy and slow, particularly verilator

localparam [4:0] REGADDR_MASK = {~|EXTENSION_E, 4'hf};

always @ (*) begin
	// Pass through by default
	d_rs1             = raw_rs1 & REGADDR_MASK;
	d_rs2             = raw_rs2 & REGADDR_MASK;
	d_rd              = raw_rd  & REGADDR_MASK;
	d_imm             = raw_imm;
	d_alusrc_a        = raw_alusrc_a;
	d_alusrc_b        = raw_alusrc_b;
	d_aluop           = raw_aluop;
	d_memop           = raw_memop;
	d_mulop           = raw_mulop;
	d_csr_ren         = raw_csr_ren;
	d_csr_wen         = raw_csr_wen;
	d_csr_wtype       = raw_csr_wtype;
	d_csr_w_imm       = raw_csr_w_imm;
	d_branchcond      = raw_branchcond;
	d_addr_is_regoffs = raw_addr_is_regoffs;
	d_except          = raw_except;
	d_sleep_wfi       = raw_sleep_wfi;
	d_sleep_block     = raw_sleep_block;
	d_sleep_unblock   = raw_sleep_unblock;
	d_fence_i         = raw_fence_i;
	d_fence_d         = raw_fence_d;

	if (d_invalid || d_starved || d_except_instr_bus_fault || partial_predicted_branch) begin
		d_rs1             = {W_REGADDR{1'b0}};
		d_rs2             = {W_REGADDR{1'b0}};
		d_rd              = {W_REGADDR{1'b0}};
		d_memop           = MEMOP_NONE;
		d_branchcond      = BCOND_NEVER;
		d_csr_ren         = 1'b0;
		d_csr_wen         = 1'b0;
		d_except          = EXCEPT_NONE;
		d_sleep_wfi       = 1'b0;
		d_sleep_block     = 1'b0;
		d_sleep_unblock   = 1'b0;
		d_fence_i         = 1'b0;
		d_fence_d         = 1'b0;

		if (EXTENSION_M)
			d_aluop = ALUOP_ADD;

		if (d_except_instr_bus_fault)
			d_except = EXCEPT_INSTR_FAULT;
		else if (d_invalid && !d_starved)
			d_except = EXCEPT_INSTR_ILLEGAL;
	end
	if (partial_predicted_branch) begin
		d_addr_is_regoffs = 1'b0;
		d_branchcond = BCOND_ALWAYS;
	end
	if (cir_lock_prev) begin
		d_branchcond = BCOND_NEVER;
	end
end

endmodule

`ifndef YOSYS
`default_nettype wire
`endif
