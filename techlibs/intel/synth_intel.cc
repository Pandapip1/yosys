/*
 *  yosys -- Yosys Open SYnthesis Suite
 *
 *  Copyright (C) 2012  Claire Xenia Wolf <claire@yosyshq.com>
 *  Copyright (C) 2024  Richard Herveille <richard.herveille@roalogic.com>
 *
 *  Permission to use, copy, modify, and/or distribute this software for any
 *  purpose with or without fee is hereby granted, provided that the above
 *  copyright notice and this permission notice appear in all copies.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 *  WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 *  MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 *  ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 *  WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 *  ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 *  OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 */

#include "kernel/celltypes.h"
#include <fstream>
#include "kernel/log.h"
#include "kernel/register.h"
#include "kernel/rtlil.h"

USING_YOSYS_NAMESPACE
PRIVATE_NAMESPACE_BEGIN

struct SynthIntelPass : public ScriptPass {
	SynthIntelPass() : ScriptPass("synth_intel", "synthesis for Intel (Altera) FPGAs.") { experimental(); }

	void on_register() override
	{
		target_register.emplace("intel", Target{
			"Intel (Altera)",
			{
				{"max10", {
					"MAX 10",
					{"+/intel/max10/cells_sim.v", "+/intel/common/m9k_bb.v", "+/intel/common/altpll_bb.v"}
				}},
				{"cycloneiv", {
					"Cyclone IV",
					{"+/intel/cycloneiv/cells_sim.v", "+/intel/common/m9k_bb.v", "+/intel/common/altpll_bb.v"}
				}},
				{"cycloneive", {
					"Cyclone IVe",
					{"+/intel/cycloneive/cells_sim.v", "+/intel/common/m9k_bb.v", "+/intel/common/altpll_bb.v"}
				}},
				{"cyclone10lp", {
					"Cyclone 10LP",
					{"+/intel/cyclone10lp/cells_sim.v", "+/intel/common/m9k_bb.v", "+/intel/common/altpll_bb.v"}
				}},
				{"maxii", {
					"MAX II (estimation only)",
					{"+/intel/max10/cells_sim.v"}
				}}
			}
		});
	}

	void help() override
	{
		//   |---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|
		log("\n");
		log("    synth_intel [options]\n");
		log("\n");
		log("This command runs synthesis for Intel FPGAs.\n");
		log("\n");
		log("    -family <max10 | cyclone10lp | cycloneiv | cycloneive | maxii>\n");
		log("        generate the synthesis netlist for the specified family.\n");
		log("        MAX10 is the default target if no family argument specified.\n");
		log("        For Cyclone IV GX devices, use cycloneiv argument; for Cyclone IV E, use\n");
		log("        cycloneive. For Cyclone V and Cyclone 10 GX, use the synth_intel_alm\n");
		log("        backend instead.\n");
		log("        maxii maps through MAX 10 cells (same 4-input LUT and register\n");
		log("        controls), then intel_maxii_pack turns them into maxii_lcell atoms\n");
		log("        for -vqm. No block RAM, DSP or carry chains (-carry) yet.\n");
		log("\n");
		log("    -les <n>\n");
		log("        compare the intel_le_stat estimate against a device of <n> LEs\n");
		log("        (e.g. 240 for an EPM240)\n");
		log("\n");
		log("    -top <module>\n");
		log("        use the specified module as top module (default='top')\n");
		log("\n");
		log("    -vqm <file>\n");
		log("        write the design to the specified Verilog Quartus Mapping File. Writing\n");
		log("        of an output file is omitted if this parameter is not specified.\n");
		log("        Note that this backend has not been tested and is likely incompatible\n");
		log("        with recent versions of Quartus.\n");
		log("\n");
		log("    -vpr <file>\n");
		log("        write BLIF files for VPR flow experiments. The synthesized BLIF output\n");
		log("        file is not compatible with the Quartus flow. Writing of an\n");
		log("        output file is omitted if this parameter is not specified.\n");
		log("\n");
		log("    -run <from_label>:<to_label>\n");
		log("        only run the commands between the labels (see below). an empty\n");
		log("        from label is synonymous to 'begin', and empty to label is\n");
		log("        synonymous to the end of the command list.\n");
		log("\n");
		log("    -dff\n");
		log("        pass DFFs to ABC to perform sequential logic optimisations\n");
		log("        (EXPERIMENTAL)\n");
		log("\n");
		log("    -iopads\n");
		log("        use IO pad cells in output netlist\n");
		log("\n");
		log("    -nobram\n");
		log("        do not use block RAM cells in output netlist\n");
		log("\n");
		log("    -nodsp\n");
		log("        do not map multipliers to MUL18/MUL9 cells\n");
		log("\n");
		log("    -noflatten\n");
		log("        do not flatten design before synthesis\n");
		log("\n");
		log("    -area\n");
		log("        map LUTs for area instead of delay (abc with an area-recovery\n");
		log("        script instead of abc9 -W 300); useful for small CPLDs/FPGAs\n");
		log("\n");
		log("    -depth <n>\n");
		log("        two-pass mapping for speed under an area budget: first the -area\n");
		log("        mapping, then re-map that result for at most <n> LUT levels between\n");
		log("        registers/ports with area recovery (if -D, mfs2). Starting from the\n");
		log("        size optimum keeps the LUT count close to it. ABC can't go below its\n");
		log("        best possible depth and returns that depth instead.\n");
		log("\n");
		log("    -depth_direct\n");
		log("        with -depth, skip the area pass and map for depth directly (with area\n");
		log("        recovery). Usually larger, but a different starting point for a search.\n");
		log("\n");
		log("    -abc_seed <n>\n");
		log("        randomly reorder the logic before -area/-depth mapping (ABC permute\n");
		log("        -S <n>). Heuristic LUT mapping depends on that order, so different\n");
		log("        seeds give different (equivalent) netlists; useful to search for one\n");
		log("        that fits. 0 (default) keeps the original order.\n");
		log("\n");
		log("    -carry\n");
		log("        map adders, subtractors and counters (wider than 2 bits) onto LE\n");
		log("        carry chains, one arithmetic-mode LE per bit\n");
		log("\n");
		log("    -sclr\n");
		log("        map synchronous resets (to zero) onto the sclr input of the LE\n");
		log("        register instead of building them from LUT logic. sclr is a\n");
		log("        LAB-wide signal, so each distinct reset net needs its own LABs;\n");
		log("        see intel_le_stat for the effect on LE/LAB usage.\n");
		log("\n");
		log("    -sclr_min <n>\n");
		log("        implies -sclr; resets shared by fewer than <n> register bits stay in\n");
		log("        logic so they don't fragment LABs (default: 8)\n");
		log("\n");
		log("The following commands are executed by this synthesis command:\n");
		help_script();
		log("\n");
	}

	string top_opt, family_opt, vout_file, blif_file, lib_family;
	int les, sclr_min, depth, abc_seed;
	bool depth_direct;
	bool flatten, nobram, dff, nodsp, iopads, sclr, carry, area;

	void clear_flags() override
	{
		top_opt = "-auto-top";
		family_opt = "max10";
		lib_family = "max10";
		vout_file = "";
		blif_file = "";
		flatten = true;
		nobram = false;
		dff = false;
		nodsp = false;
		iopads = false;
		sclr = false;
		carry = false;
		area = false;
		les = 0;
		sclr_min = 8;
		depth = 0;
		abc_seed = 0;
		depth_direct = false;
	}

	void execute(std::vector<std::string> args, RTLIL::Design *design) override
	{
		string run_from, run_to;
		clear_flags();

		size_t argidx;
		for (argidx = 1; argidx < args.size(); argidx++) {
			if (args[argidx] == "-family" && argidx + 1 < args.size()) {
				family_opt = args[++argidx];
				continue;
			}
			if (args[argidx] == "-top" && argidx + 1 < args.size()) {
				top_opt = "-top " + args[++argidx];
				continue;
			}
			if (args[argidx] == "-vqm" && argidx + 1 < args.size()) {
				vout_file = args[++argidx];
				log_warning("The Quartus backend has not been tested recently and is likely incompatible with modern versions of Quartus.\n");
				continue;
			}
			if (args[argidx] == "-vpr" && argidx + 1 < args.size()) {
				blif_file = args[++argidx];
				continue;
			}
			if (args[argidx] == "-run" && argidx + 1 < args.size()) {
				size_t pos = args[argidx + 1].find(':');
				if (pos == std::string::npos)
					break;
				run_from = args[++argidx].substr(0, pos);
				run_to = args[argidx].substr(pos + 1);
				continue;
			}
			if (args[argidx] == "-iopads") {
				iopads = true;
				continue;
			}
			if (args[argidx] == "-dff") {
				dff = true;
				continue;
			}
			if (args[argidx] == "-nodsp") {
				nodsp = true;
				continue;
			}
			if (args[argidx] == "-nobram") {
				nobram = true;
				continue;
			}
			if (args[argidx] == "-les" && argidx + 1 < args.size()) {
				les = atoi(args[++argidx].c_str());
				continue;
			}
			if (args[argidx] == "-depth" && argidx + 1 < args.size()) {
				depth = atoi(args[++argidx].c_str());
				continue;
			}
			if (args[argidx] == "-depth_direct") {
				depth_direct = true;
				continue;
			}
			if (args[argidx] == "-abc_seed" && argidx + 1 < args.size()) {
				abc_seed = atoi(args[++argidx].c_str());
				continue;
			}
			if (args[argidx] == "-area") {
				area = true;
				continue;
			}
			if (args[argidx] == "-carry") {
				carry = true;
				continue;
			}
			if (args[argidx] == "-sclr_min" && argidx + 1 < args.size()) {
				sclr = true;
				sclr_min = atoi(args[++argidx].c_str());
				continue;
			}
			if (args[argidx] == "-sclr") {
				sclr = true;
				continue;
			}
			if (args[argidx] == "-noflatten") {
				flatten = false;
				continue;
			}
			if (args[argidx] == "-retime") {
				// Removed: ABC9 does not support retiming.
				continue;
			}
			break;
		}
		extra_args(args, argidx, design);

		if (!design->full_selection())
			log_cmd_error("This command only operates on fully selected designs!\n");

		if (family_opt == "cyclonev")
			log_cmd_error("Cyclone V synthesis has been moved to synth_intel_alm.\n");

		if (family_opt != "max10" &&
		    family_opt != "cycloneiv" &&
		    family_opt != "cycloneive" &&
		    family_opt != "cyclone10lp" &&
		    family_opt != "maxii")
			log_cmd_error("Invalid or no family specified: '%s'\n", family_opt);

		if (family_opt != "max10")
			nodsp = true;

		// cell library used for the family (MAX II is modelled with MAX 10 cells)
		lib_family = family_opt == "maxii" ? "max10" : family_opt;
		if (family_opt == "maxii") {
			nobram = true;
			if (carry)
				log_cmd_error("-carry is not supported for -family maxii (MAX II carry chains differ).\n");
		}

		log_header(design, "Executing SYNTH_INTEL pass.\n");
		log_push();

		run_script(design, run_from, run_to);

		log_pop();
	}

	void script() override
	{
		if (check_label("begin")) {
			if (check_label("family"))
				run(stringf("read_verilog -sv -lib +/intel/%s/cells_sim.v", lib_family));

			if (carry || help_mode)
				run("read_verilog -specify -lib -icells +/intel/common/arith_le_box.v", "(if -carry)");

			// Misc and common cells
			run("read_verilog -sv -lib +/intel/common/m9k_bb.v");
			run("read_verilog -sv -lib +/intel/common/altpll_bb.v");
			run(stringf("hierarchy -check %s", help_mode ? "-top <top>" : top_opt));
		}

		if (check_label("coarse")) {
			run("proc");
			if (flatten || help_mode) {
				run("check");
				run("flatten", "(skip if -noflatten)");
			}
			run("tribuf -logic");
			run("deminout");
			run("opt_expr");
			run("check");
			run("opt_clean");
			run("opt -nodffe -nosdff");
			run("fsm");
			run("opt");
			run("wreduce");
			run("peepopt");
			run("opt_clean");
			run("techmap -map +/cmp2lut.v -D LUT_WIDTH=4");
			run("opt_expr");
			run("opt_clean");

			if (help_mode) {
				run("techmap -map +mul2dsp.v [...]", "(unless -nodsp)");
			} else if (!nodsp) {
				run("techmap -map +/mul2dsp.v -D DSP_A_MAXWIDTH=18 -D DSP_B_MAXWIDTH=18  -D DSP_A_MINWIDTH=10 -D DSP_B_MINWIDTH=4 -D DSP_NAME=$__MUL18X18");
					run("chtype -set $mul t:$__soft_mul");
					run("techmap -map +/mul2dsp.v -D DSP_A_MAXWIDTH=18 -D DSP_B_MAXWIDTH=18  -D DSP_A_MINWIDTH=4 -D DSP_B_MINWIDTH=10 -D DSP_NAME=$__MUL18X18");
					run("chtype -set $mul t:$__soft_mul");
					run("techmap -map +/mul2dsp.v -D DSP_A_MAXWIDTH=9 -D DSP_B_MAXWIDTH=9  -D DSP_A_MINWIDTH=4 -D DSP_B_MINWIDTH=4 -D DSP_NAME=$__MUL9X9");
					run("chtype -set $mul t:$__soft_mul");
				run("alumacc");
				run(stringf("techmap -map +/intel/%s/dsp_map.v", family_opt));
			} else {
				run("alumacc");
			}
			if (carry || help_mode)
				run("techmap -map +/intel/common/arith_le_map.v", "(if -carry)");
			run("opt");
			run("memory -nomap");
			run("opt_clean");
		}

		if (!nobram && check_label("map_bram", "(skip if -nobram)")) {
				if (family_opt == "cycloneiv" ||
				    family_opt == "cycloneive" ||
				    family_opt == "max10" ||
				    help_mode) {
				run("memory_bram -rules +/intel/common/brams_m9k.txt", "(if applicable for family)");
				run("techmap -map +/intel/common/brams_map_m9k.v", "(if applicable for family)");
			} else {
				log_warning("BRAM mapping is not currently supported for %s.\n", family_opt);
			}
		}

		if (check_label("map_ffram")) {
			run("opt -fast -mux_undef -undriven -fine -full");
			run("memory_map");
			run("opt -undriven -fine");
			run("techmap -map +/techmap.v");
			run("opt -full");
			run("clean -purge");
			run("setundef -undriven -zero");
		}

		if (check_label("map_ffs")) {
			if (sclr || help_mode)
				run(help_mode ? string("intel_sclr_groups -min <n>") : stringf("intel_sclr_groups -min %d", sclr_min), "(if -sclr)");
			// MAX II registers always power up low: there is no power-up-high
			// configuration bit, and Quartus silently ignores power_up "high" on
			// maxii_lcell atoms.  So for maxii only init 0 is legal; dfflegalize then
			// implements init-1 registers by inverting their D and Q (NOT-gate push-back).
			string init = family_opt == "maxii" ? "0" : "01";
			if (help_mode)
				run("dfflegalize -cell $_DFFE_PN0P_ <init> [-cell $_SDFFCE_PP0P_ <init>]", "(sclr cell only with -sclr; <init> is 0 for maxii, else 01)");
			else
				run(stringf("dfflegalize -cell $_DFFE_PN0P_ %s", init.c_str()) + (sclr ? stringf(" -cell $_SDFFCE_PP0P_ %s", init.c_str()) : ""));
			run("techmap -map +/intel/common/ff_map.v");
		}

		if (check_label("map_luts")) {
			if (area || depth > 0 || help_mode) {
				run("techmap", "(if -area or -depth)");
				run("opt -fast", "(if -area or -depth)");
			}
			bool area_pass = area || (depth > 0 && !depth_direct);
			if (area_pass || help_mode) {
				std::string file = proc_share_dirname() + "intel/common/abc_area.script";
				if (abc_seed > 0) {
					// prepend the permutation to the area script
					std::string tmp = get_base_tmpdir() + stringf("/yosys-abc-area-%d.script", abc_seed);
					std::ifstream in(file);
					std::ofstream out(tmp);
					out << "strash\npermute -S " << abc_seed << "\n" << in.rdbuf();
					file = tmp;
				}
				run("abc -lut 4 -script " + file, "(if -area or -depth)");
			}
			if (depth > 0 || help_mode) {
				// Second pass, starting from the area-optimized structure: lower
				// the LUTs back to gates and re-map under a depth constraint with
				// area recovery.  Starting from the size optimum keeps the result
				// near it (a direct depth-first mapping lands 5-20 LUTs higher).
				if (area_pass) {
					run("lut2mux", "(if -depth)");
					run("opt -fast", "(if -depth)");
				}
				// inline ABC script: ',' becomes ' ' and ';' separates commands
				std::string script = "+";
				if (!area_pass && abc_seed > 0)
					script += stringf("strash;permute,-S,%d;", abc_seed);
				for (int i = 0; i < 2; i++)
					script += stringf("%sstrash;dch,-f;if,-K,4,-D,%d,-F,4,-A,4;mfs2", i ? ";" : "", help_mode ? 0 : depth);
				run(help_mode ? string("abc -lut 4 -script <depth-constrained script>") : "abc -lut 4 -script " + script, "(if -depth)");
			}
			if ((!area && depth == 0) || help_mode)
				run("abc9 -lut 4 -W 300" + string(dff ? " -dff" : ""), "(unless -area or -depth)");
			run("clean");
			run("opt -fast");
			run("autoname");
			run("clean");
		}

		if (check_label("map_cells")) {
			if (iopads || help_mode)
				run("iopadmap -bits -outpad $__outpad I:O -inpad $__inpad O:I A:top", "(if -iopads)");
			run(stringf("techmap -map +/intel/%s/cells_map.v", lib_family));
			run("clean -purge");
		}

		if (check_label("check")) {
			run("hierarchy -check");
			run("stat");
			run(les > 0 ? stringf("intel_le_stat -les %d", les) : string("intel_le_stat"));
			run("check -noinit");
			run("blackbox =A:whitebox");
		}

		if (check_label("vqm")) {
			if ((!vout_file.empty() && family_opt == "maxii") || help_mode)
				run("intel_maxii_pack; splitnets; opt_clean -purge; setundef -zero", "(for -family maxii)");
			if (!vout_file.empty() || help_mode)
				run(stringf("write_verilog -attr2comment -defparam -nohex -decimal -renameprefix syn_ %s",
					    help_mode ? "<file-name>" : vout_file));
		}

		if (check_label("vpr")) {
			if (!blif_file.empty() || help_mode) {
				run(stringf("opt_clean -purge"));
				run(stringf("write_blif %s", help_mode ? "<file-name>" : blif_file));
			}
		}
	}
} SynthIntelPass;

PRIVATE_NAMESPACE_END
