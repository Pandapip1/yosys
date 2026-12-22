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

USING_YOSYS_NAMESPACE
PRIVATE_NAMESPACE_BEGIN

// Convert a synth_intel -family maxii netlist (MAX 10 style
// fiftyfivenm_lcell_comb LUTs and dffeas registers) into MAX II maxii_lcell
// atoms, which hold a 4-input LUT and a register each.  A register is packed
// with the LUT that drives its D input; leftover LUTs become comb-only cells
// and leftover registers get a pass-through LUT (lut_mask "aaaa" = dataa).
//
// maxii_lcell register semantics (Quartus maxii_atoms.v): aclr is active
// high; with synch_mode "on", sclr (priority) and sload (from datac) act
// while ena is high.  There is no preset; power_up sets the initial value.

struct MaxiiPackPass : public Pass {
	MaxiiPackPass() : Pass("intel_maxii_pack", "pack LUTs and registers into MAX II maxii_lcell atoms") {}

	void help() override
	{
		//   |---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|
		log("\n");
		log("    intel_maxii_pack [selection]\n");
		log("\n");
		log("Replace fiftyfivenm_lcell_comb (normal mode) and dffeas cells produced by\n");
		log("synth_intel -family maxii with maxii_lcell atoms for a Quartus VQM netlist.\n");
		log("A register is packed into the LE of the LUT driving its D input. Arithmetic-\n");
		log("mode cells, asynchronous preset/load and synchronous load are not supported\n");
		log("and produce an error.\n");
		log("\n");
	}

	void execute(std::vector<std::string> args, RTLIL::Design *design) override
	{
		size_t argidx = 1;
		extra_args(args, argidx, design);
		log_header(design, "Executing INTEL_MAXII_PACK pass.\n");

		TwinePool &tw = design->twines();
		auto id = [&](const char *name) { return tw.add(std::string_view(std::string("\\") + name)); };
		IdString id_lut = id("fiftyfivenm_lcell_comb"), id_ff = id("dffeas"), id_le = id("maxii_lcell");
		IdString p_dataa = id("dataa"), p_datab = id("datab"), p_datac = id("datac"), p_datad = id("datad");
		IdString p_combout = id("combout"), p_cin = id("cin"), p_cout = id("cout");
		IdString p_d = id("d"), p_q = id("q"), p_clk = id("clk"), p_ena = id("ena"), p_clrn = id("clrn"),
			p_prn = id("prn"), p_aload = id("aload"), p_sclr = id("sclr"), p_sload = id("sload"),
			p_aclr = id("aclr"), p_regout = id("regout");
		IdString k_mask = id("lut_mask"), k_sum = id("sum_lutc_input"), k_power = id("power_up");
		IdString k_opmode = id("operation_mode"), k_synch = id("synch_mode"), k_outmode = id("output_mode"),
			k_casc = id("register_cascade_mode"), k_cinused = id("cin_used");

		for (auto module : design->selected_modules())
		{
			// inverters left by the LUT map (1-input LUTs) become LUT cells too,
			// since a VQM netlist can only contain atoms and plain connections
			std::vector<Cell*> nots;
			for (auto cell : module->selected_cells())
				if (cell->type.in(ID($_NOT_), ID($not)))
					nots.push_back(cell);
			for (auto cell : nots) {
				SigSpec a = cell->getPort(ID::A), y = cell->getPort(ID::Y);
				for (int i = 0; i < GetSize(y); i++) {
					Cell *lut = module->addCell(NEW_ID, id_lut);
					lut->setParam(k_mask, Const(0x5555, 16));     // ~dataa
					lut->setParam(k_sum, Const("datac"));
					lut->setPort(p_dataa, a[i]);
					lut->setPort(p_datab, State::S1);
					lut->setPort(p_datac, State::S1);
					lut->setPort(p_datad, State::S1);
					lut->setPort(p_combout, y[i]);
				}
				module->remove(cell);
			}

			SigMap sigmap(module);
			dict<SigBit, Cell*> lut_of;     // combout bit -> LUT
			dict<SigBit, int> uses;         // driver bit -> number of sinks
			std::vector<Cell*> luts, ffs;

			for (auto cell : module->selected_cells()) {
				if (cell->type == id_lut) {
					luts.push_back(cell);
					if (cell->hasPort(p_combout))
						for (auto bit : sigmap(cell->getPort(p_combout)))
							lut_of[bit] = cell;
				} else if (cell->type == id_ff) {
					ffs.push_back(cell);
				}
			}
			for (auto cell : module->cells())
				for (auto &conn : cell->connections())
					if (cell->input(conn.first))
						for (auto bit : sigmap(conn.second))
							uses[bit]++;
			for (auto wire : module->wires())
				if (wire->port_output)
					for (auto bit : sigmap(wire))
						uses[bit]++;

			auto port = [&](Cell *c, IdString p, State dflt) -> SigBit {
				if (!c->hasPort(p) || GetSize(c->getPort(p)) < 1)
					return SigBit(dflt);
				return sigmap(c->getPort(p)[0]);
			};
			auto mask_hex = [&](Cell *lut) -> std::string {
				Const m = lut->getParam(k_mask);
				int v = 0;
				for (int i = 0; i < 16 && i < GetSize(m); i++)
					if (m[i] == State::S1)
						v |= 1 << i;
				return stringf("%04x", v);
			};

			int n_paired = 0, n_lut_only = 0, n_reg_only = 0;
			pool<Cell*> lut_used;

			auto make_le = [&](Cell *lut, Cell *ff) {
				Cell *le = module->addCell(NEW_ID, id_le);
				le->setParam(k_opmode, Const("normal"));
				le->setParam(k_sum, Const("datac"));
				le->setParam(k_casc, Const("off"));
				le->setParam(k_cinused, Const("false"));
				if (lut) {
					if (lut->hasParam(k_sum) && lut->getParam(k_sum).decode_string() != "datac")
						log_error("%s: arithmetic-mode LUTs are not supported for MAX II (don't use -carry).\n",
								tw.unescaped_str(lut->name).c_str());
					le->setParam(k_mask, Const(mask_hex(lut)));
					for (auto p : {p_dataa, p_datab, p_datac, p_datad})
						le->setPort(p, lut->hasPort(p) ? lut->getPort(p) : SigSpec(State::S1));
				} else {
					le->setParam(k_mask, Const("aaaa"));      // combout = dataa
					le->setPort(p_dataa, ff->getPort(p_d));
					for (auto p : {p_datab, p_datac, p_datad})
						le->setPort(p, State::S1);
				}
				bool comb_used = false;
				if (lut) {
					SigSpec co = lut->getPort(p_combout);
					int sinks = uses.count(sigmap(co[0])) ? uses.at(sigmap(co[0])) : 0;
					comb_used = sinks > (ff ? 1 : 0);
					if (comb_used || !ff)
						le->setPort(p_combout, co);
				}
				if (ff) {
					if (port(ff, p_prn, State::S1) != State::S1 || port(ff, p_aload, State::S0) != State::S0)
						log_error("%s: asynchronous preset/load are not supported for MAX II.\n",
								tw.unescaped_str(ff->name).c_str());
					if (port(ff, p_sload, State::S0) != State::S0)
						log_error("%s: synchronous load is not supported yet.\n", tw.unescaped_str(ff->name).c_str());
					SigBit clrn = port(ff, p_clrn, State::S1);
					if (clrn != State::S1) {
						Wire *w = module->addWire(NEW_ID);
						Cell *inv = module->addCell(NEW_ID, id_le);
						inv->setParam(k_mask, Const("5555"));
						inv->setParam(k_opmode, Const("normal"));
						inv->setParam(k_sum, Const("datac"));
						inv->setParam(k_outmode, Const("comb_only"));
						inv->setParam(k_synch, Const("off"));
						inv->setParam(k_casc, Const("off"));
						inv->setParam(k_cinused, Const("false"));
						inv->setParam(k_power, Const("low"));
						inv->setPort(p_dataa, clrn);
						for (auto p : {p_datab, p_datac, p_datad})
							inv->setPort(p, State::S1);
						inv->setPort(p_combout, w);
						le->setPort(p_aclr, w);
					}
					SigBit sclr = port(ff, p_sclr, State::S0);
					le->setParam(k_synch, Const(sclr != State::S0 ? "on" : "off"));
					if (sclr != State::S0) {
						le->setPort(p_sclr, sclr);
						le->setPort(p_sload, State::S0);
					}
					le->setPort(p_clk, ff->getPort(p_clk));
					le->setPort(p_ena, ff->hasPort(p_ena) ? ff->getPort(p_ena) : SigSpec(State::S1));
					le->setPort(p_regout, ff->getPort(p_q));
					le->setParam(k_power, ff->hasParam(k_power) ? ff->getParam(k_power) : Const("low"));
					le->setParam(k_outmode, Const(comb_used ? "reg_and_comb" : "reg_only"));
				} else {
					le->setParam(k_power, Const("low"));
					le->setParam(k_synch, Const("off"));
					le->setParam(k_outmode, Const("comb_only"));
				}
			};

			for (auto ff : ffs) {
				SigBit d = port(ff, p_d, State::Sx);
				auto it = lut_of.find(d);
				Cell *lut = (it != lut_of.end() && !lut_used.count(it->second)) ? it->second : nullptr;
				if (lut) {
					lut_used.insert(lut);
					n_paired++;
				} else {
					n_reg_only++;
				}
				make_le(lut, ff);
			}
			for (auto lut : luts)
				if (!lut_used.count(lut)) {
					make_le(lut, nullptr);
					n_lut_only++;
				}
			for (auto c : luts) module->remove(c);
			for (auto c : ffs) module->remove(c);

			// tri-state drivers: MAX II has tri-states only in its I/O cells, so a $_TBUF_ driving a
			// module port becomes a maxii_io; a port that is also read (inout) is read through combout
			IdString id_io = id("maxii_io"), p_datain = id("datain"), p_oe = id("oe"), p_padio = id("padio");
			IdString k_bus_hold = id("bus_hold"), k_open_drain = id("open_drain_output");
			std::vector<Cell*> tbufs;
			for (auto cell : module->cells())
				if (cell->type == ID($_TBUF_))
					tbufs.push_back(cell);
			for (auto tb : tbufs) {
				SigBit y = tb->getPort(ID::Y);
				if (y.wire == nullptr || !(y.wire->port_output || y.wire->port_input))
					log_error("%s: tri-state driver %s drives %s, which is not a module port; MAX II has tri-states only on pins.\n",
							tw.unescaped_str(module->name).c_str(), tw.unescaped_str(tb->name).c_str(), log_signal(y));
				bool read_back = y.wire->port_input;
				Cell *io = module->addCell(NEW_ID, id_io);
				io->setParam(k_opmode, Const(read_back ? "bidir" : "output"));
				io->setParam(k_bus_hold, Const("false"));
				io->setParam(k_open_drain, Const("false"));
				io->setPort(p_datain, tb->getPort(ID::A));
				io->setPort(p_oe, tb->getPort(ID::E));
				io->setPort(p_padio, y);
				if (read_back) {
					Wire *in = module->addWire(NEW_ID);
					io->setPort(p_combout, in);
					std::vector<std::tuple<Cell*, IdString, SigSpec>> rewired;
					for (auto cell : module->cells()) {
						if (cell == io || cell == tb)
							continue;
						for (auto &conn : cell->connections()) {
							if (conn.first.in(p_combout, p_regout, p_cout, p_padio))
								continue;
							SigSpec sig = conn.second;
							bool hit = false;
							for (auto &bit : sig)
								if (bit == y) { bit = in; hit = true; }
							if (hit)
								rewired.emplace_back(cell, conn.first, sig);
						}
					}
					for (auto &r : rewired)
						std::get<0>(r)->setPort(std::get<1>(r), std::get<2>(r));
					std::vector<RTLIL::SigSig> conns = module->connections();
					module->new_connections(std::vector<RTLIL::SigSig>());
					for (auto &sc : conns) {
						SigSpec rhs = sc.second;
						for (auto &bit : rhs)
							if (bit == y)
								bit = in;
						module->connect(sc.first, rhs);
					}
				}
				module->remove(tb);
			}

			for (auto cell : module->cells())
				if (cell->type != id_le && cell->type.begins_with("$"))
					log_error("%s: cell %s of type %s can't be written to a MAX II VQM netlist.\n",
							tw.unescaped_str(module->name).c_str(), tw.unescaped_str(cell->name).c_str(),
							tw.unescaped_str(cell->type).c_str());

			log("  %s: %d LUT+register LEs, %d LUT-only LEs, %d register-only LEs (%d total)\n",
					tw.unescaped_str(module->name).c_str(), n_paired, n_lut_only, n_reg_only,
					n_paired + n_lut_only + n_reg_only);
		}
	}
} MaxiiPackPass;

PRIVATE_NAMESPACE_END
