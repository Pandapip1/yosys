/*
 *  yosys -- Yosys Open SYnthesis Suite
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

#include "kernel/yosys.h"
#include "kernel/sigtools.h"
#include "kernel/ff.h"
#include "kernel/ffinit.h"

USING_YOSYS_NAMESPACE
PRIVATE_NAMESPACE_BEGIN

// Logic element / LAB estimate for Intel's LE-based architectures (MAX II,
// MAX 10, Cyclone IV, Cyclone 10 LP) on a synth_intel netlist.
//
// An LE holds one 4-input LUT and one register.  A register fed by a LUT
// shares that LUT's LE; with register packing a register fed from elsewhere
// can share an LE with an unrelated LUT.  LEs are grouped into LABs (10 LEs on
// these parts) whose register control signals are shared: a LAB has one
// synchronous clear and one synchronous load, which act on every register in
// the LAB, and two clock / clock-enable pairs and two asynchronous clears.
// Registers with different sync clear/load nets therefore can't share a LAB.

struct IntelLeStatPass : public Pass {
	IntelLeStatPass() : Pass("intel_le_stat", "estimate LE and LAB usage for Intel LE-based devices") {}

	void help() override
	{
		//   |---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|
		log("\n");
		log("    intel_le_stat [options] [selection]\n");
		log("\n");
		log("Estimate logic element (LE) and logic array block (LAB) usage of a design\n");
		log("mapped by synth_intel (*_lcell_comb LUTs and dffeas registers).\n");
		log("\n");
		log("A register whose D input comes from a LUT shares that LUT's LE. The\n");
		log("remaining registers are counted both with register packing (sharing an LE\n");
		log("with an unrelated LUT) and without. The LAB bound accounts for LAB-wide\n");
		log("register controls: registers with different synchronous clear/load nets\n");
		log("need separate LABs. The number of clock/enable pairs is reported too (a\n");
		log("LAB has two; the fitter can move extra enables into LUTs at some cost).\n");
		log("Placement and routing can only add to these numbers.\n");
		log("\n");
		log("    -lab <n>\n");
		log("        LEs per LAB (default: 10)\n");
		log("\n");
		log("    -les <n>\n");
		log("        device LE count to compare against (e.g. 240 for an EPM240)\n");
		log("\n");
	}

	void execute(std::vector<std::string> args, RTLIL::Design *design) override
	{
		int lab_size = 10, budget = 0;

		size_t argidx;
		for (argidx = 1; argidx < args.size(); argidx++) {
			if (args[argidx] == "-lab" && argidx + 1 < args.size()) {
				lab_size = atoi(args[++argidx].c_str());
				continue;
			}
			if (args[argidx] == "-les" && argidx + 1 < args.size()) {
				budget = atoi(args[++argidx].c_str());
				continue;
			}
			break;
		}
		extra_args(args, argidx, design);
		if (lab_size < 1)
			log_cmd_error("Invalid LAB size %d.\n", lab_size);

		log_header(design, "Executing INTEL_LE_STAT pass (LE/LAB estimate).\n");

		// names outside kernel/constids.inc are looked up in the design's pool
		const TwinePool &tw = design->twines();
		IdString id_dffeas = tw.find("\\dffeas"), id_combout = tw.find("\\combout");
		IdString id_d = tw.find("\\d"), id_clk = tw.find("\\clk"), id_ena = tw.find("\\ena");
		IdString id_sclr = tw.find("\\sclr"), id_sload = tw.find("\\sload"), id_clrn = tw.find("\\clrn");

		for (auto module : design->selected_modules())
		{
			SigMap sigmap(module);
			dict<SigBit, Cell*> lut_driver;
			std::vector<Cell*> luts, ffs;

			for (auto cell : module->selected_cells()) {
				std::string type = tw.str(cell->type);
				static const std::string suffix = "_lcell_comb";
				if (type.size() >= suffix.size() && type.compare(type.size() - suffix.size(), suffix.size(), suffix) == 0) {
					luts.push_back(cell);
					if (!id_combout.empty() && cell->hasPort(id_combout))
						for (auto bit : sigmap(cell->getPort(id_combout)))
							lut_driver[bit] = cell;
				} else if (!id_dffeas.empty() && cell->type == id_dffeas) {
					ffs.push_back(cell);
				}
			}

			auto port_bit = [&](Cell *cell, IdString port, State dflt) -> SigBit {
				if (port.empty() || !cell->hasPort(port) || GetSize(cell->getPort(port)) < 1)
					return SigBit(dflt);
				return sigmap(cell->getPort(port)[0]);
			};

			// register class = (sync clear, sync load); per class the distinct
			// (clock, enable) pairs and asynchronous clears
			struct RegClass {
				int regs = 0;
				pool<std::pair<SigBit, SigBit>> clk_ena;
				pool<SigBit> aclr;
			};
			dict<std::pair<SigBit, SigBit>, RegClass> classes;

			pool<Cell*> lut_taken;
			int paired = 0;
			for (auto ff : ffs) {
				SigBit d = port_bit(ff, id_d, State::S0);
				auto it = lut_driver.find(d);
				if (it != lut_driver.end() && !lut_taken.count(it->second)) {
					lut_taken.insert(it->second);
					paired++;
				}
				SigBit sclr = port_bit(ff, id_sclr, State::S0);
				SigBit sload = port_bit(ff, id_sload, State::S0);
				auto &rc = classes[std::make_pair(sclr, sload)];
				rc.regs++;
				rc.clk_ena.insert(std::make_pair(port_bit(ff, id_clk, State::S0), port_bit(ff, id_ena, State::S1)));
				rc.aclr.insert(port_bit(ff, id_clrn, State::S1));
			}

			int n_lut = GetSize(luts), n_ff = GetSize(ffs);
			int lut_only = n_lut - paired, ff_only = n_ff - paired;
			int le_nopack = n_lut + ff_only;
			int le_pack = n_lut + std::max(0, ff_only - lut_only);

			int reg_labs = 0;
			for (auto &it : classes) {
				auto &rc = it.second;
				// sclr/sload are hard-wired in the dffeas atoms, so their classes
				// are hard limits; extra clock enables or async clears beyond two
				// per LAB can still be moved into LUT logic by the fitter
				reg_labs += (rc.regs + lab_size - 1) / lab_size;
			}
			int labs = std::max(reg_labs, (le_pack + lab_size - 1) / lab_size);

			log("\n=== %s ===\n\n", tw.unescaped_str(module->name));
			log("   LUTs (lcell_comb)                 %6d\n", n_lut);
			log("   registers (dffeas)                %6d\n", n_ff);
			log("     fed by their own LUT            %6d\n", paired);
			log("     fed from elsewhere              %6d\n", ff_only);
			log("   LUT-only LEs                      %6d\n", lut_only);
			log("   LEs, with register packing        %6d\n", le_pack);
			log("   LEs, without register packing     %6d\n", le_nopack);
			pool<std::pair<SigBit, SigBit>> all_clk_ena;
			for (auto &it : classes)
				for (auto &ce : it.second.clk_ena)
					all_clk_ena.insert(ce);
			log("   distinct clock/enable pairs       %6d  (2 per LAB; more may cost LUTs)\n", GetSize(all_clk_ena));
			log("   register classes (sclr/sload)     %6d\n", GetSize(classes));
			for (auto &it : classes) {
				if (it.first.first == State::S0 && it.first.second == State::S0)
					log("     no sync clear/load: %4d regs, %d clk/ena pairs\n",
							it.second.regs, GetSize(it.second.clk_ena));
				else
					log("     sclr %s, sload %s: %4d regs, %d clk/ena pairs\n",
							log_signal(it.first.first), log_signal(it.first.second),
							it.second.regs, GetSize(it.second.clk_ena));
			}
			log("   LABs, lower bound (%2d LEs each)   %6d  (registers alone: %d)\n", lab_size, labs, reg_labs);
			if (budget > 0) {
				int slots = budget;
				int used = std::max(le_pack, labs * lab_size);
				if (used <= slots)
					log("   fits %d LEs with %d to spare (LAB-rounded estimate %d)\n", budget, slots - used, used);
				else
					log("   does NOT fit %d LEs: over by %d (LAB-rounded estimate %d)\n", budget, used - slots, used);
			}
		}
	}
} IntelLeStatPass;

// Synchronous clear is LAB-wide on these parts: every register in a LAB shares
// one sclr net.  Mapping a reset onto sclr only pays off when enough registers
// share that reset to fill LABs; for small groups it fragments LABs, so turn
// their reset back into logic before synth_intel -sclr maps the rest.
struct IntelSclrGroupsPass : public Pass {
	IntelSclrGroupsPass() : Pass("intel_sclr_groups", "keep only large synchronous-reset groups for LE sclr") {}

	void help() override
	{
		//   |---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|
		log("\n");
		log("    intel_sclr_groups [-min <n>] [selection]\n");
		log("\n");
		log("Group flip-flops with a synchronous reset by their reset signal and turn the\n");
		log("reset into logic (as dffunmap -srst-only does) for groups of fewer than <n>\n");
		log("register bits (default: 8). Used by synth_intel -sclr, since an LE's\n");
		log("synchronous clear is shared by the whole LAB.\n");
		log("\n");
	}

	void execute(std::vector<std::string> args, RTLIL::Design *design) override
	{
		int min_group = 8;
		size_t argidx;
		for (argidx = 1; argidx < args.size(); argidx++) {
			if (args[argidx] == "-min" && argidx + 1 < args.size()) {
				min_group = atoi(args[++argidx].c_str());
				continue;
			}
			break;
		}
		extra_args(args, argidx, design);
		log_header(design, "Executing INTEL_SCLR_GROUPS pass (min group %d).\n", min_group);

		for (auto module : design->selected_modules()) {
			SigMap sigmap(module);
			FfInitVals initvals(&sigmap, module);
			dict<std::pair<SigBit, bool>, std::vector<Cell*>> groups;
			dict<std::pair<SigBit, bool>, int> bits;

			for (auto cell : module->selected_cells()) {
				if (!cell->is_builtin_ff())
					continue;
				FfData ff(&initvals, cell);
				if (!ff.has_clk || !ff.has_srst)
					continue;
				auto key = std::make_pair(sigmap(ff.sig_srst[0]), ff.pol_srst);
				groups[key].push_back(cell);
				bits[key] += ff.width;
			}

			int kept = 0, unmapped = 0;
			for (auto &it : groups) {
				if (bits.at(it.first) >= min_group) {
					kept += bits.at(it.first);
					continue;
				}
				for (auto cell : it.second) {
					FfData ff(&initvals, cell);
					unmapped += ff.width;
					ff.unmap_srst();
					ff.emit();
				}
			}
			log("  %d reset groups: %d register bits keep sclr, %d get the reset in logic\n",
					GetSize(groups), kept, unmapped);
		}
	}
} IntelSclrGroupsPass;

PRIVATE_NAMESPACE_END
