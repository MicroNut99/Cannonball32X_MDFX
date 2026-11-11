// hub.sv - the mapper hub of OutRun CD32X's renderer core: krikzz's map_ssf/hub.sv (MIT, krikzz/mega-ed-pub
// 7064f45) with map_orfx (the SSF mapper + the recorder + the renderer) in the SSF mapper's place.

`include "../lib_base/defs.sv"

module map_hub(

	input  MapIn mai,
	output MapOut mout
);

	assign mout =
	mai.cfg.map_idx == `MAP_SSF ? mout_ssf :
										   mout_nom;

	MapOut mout_nom;
	map_nom nom_inst(mai, mout_nom);

	MapOut mout_ssf;
	map_orfx ssf_inst(mai, mout_ssf);

endmodule
