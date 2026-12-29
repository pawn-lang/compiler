#include <console>
#pragma rational Float

new g_data: json = {
	nama: "Han",
	level: 10,
	tags: ["admin", "dev"]
};

stock MakeUser(name: string, age: int): json {
	return {
		nama: name,
		umur: age,
		aktif: true
	};
}

main() {
	// 1. Empty object & empty array
	new empty_obj: json = {};
	new empty_arr: json = [];
	assert(len(empty_obj) == 0);
	assert(len(empty_arr) == 0);
	assert(json_stringify(empty_obj) == "{}");
	assert(json_stringify(empty_arr) == "[]");

	// 2. Object literal with quoted & unquoted keys, nested array/object, null, float, bool
	new data: json = {
		"nama": "Budi",
		umur: 20,
		aktif: true,
		nilai: 3.5,
		kosong: null,
		hobi: ["coding", "gaming"],
		alamat: {
			kota: "Jakarta",
			kode: 12345
		}
	};

	assert(len(data) == 7);
	new nama: string = data["nama"];
	new umur: int = data["umur"];
	new aktif: bool = data["aktif"];
	new nilai: float = data["nilai"];
	new hobi0: string = data["hobi"][0];
	new kota: string = data["alamat"]["kota"];
	new kode: int = data["alamat"]["kode"];

	assert(nama == "Budi");
	assert(umur == 20);
	assert(aktif == true);
	assert(_:nilai == _:3.5);
	assert(json_type(data["kosong"]) == 0);
	assert(hobi0 == "coding");
	assert(len(data["hobi"]) == 2);
	assert(kota == "Jakarta");
	assert(kode == 12345);

	// 3. Array of objects (trailing comma supported!)
	new list: json = [
		{ id: 1, title: "Alpha" },
		{ id: 2, title: "Beta" },
	];
	assert(len(list) == 2);
	new id1: int = list[0]["id"];
	new t2: string = list[1]["title"];
	assert(id1 == 1);
	assert(t2 == "Beta");

	// 4. Mutation: object set, nested set, array set, json_push
	data["umur"] = 21;
	data["alamat"]["kota"] = "Bandung";
	list[0]["title"] = "Gamma";
	json_push(list, { id: 3, title: "Delta" });

	umur = data["umur"];
	kota = data["alamat"]["kota"];
	new t1: string = list[0]["title"];
	new id3: int = list[2]["id"];
	assert(umur == 21);
	assert(kota == "Bandung");
	assert(t1 == "Gamma");
	assert(len(list) == 3);
	assert(id3 == 3);

	// 5. Function returning json & stringify
	new u: json = MakeUser("Raihan", 25);
	new us: string = json_stringify(u);
	assert(us == "{\"nama\":\"Raihan\",\"umur\":25,\"aktif\":true}");

	// 6. json_parse round-trip
	new parsed: json = json_parse("{\"x\":-42,\"y\":1.25,\"ok\":false,\"arr\":[10,20],\"n\":null}");
	new px: int = parsed["x"];
	new py: float = parsed["y"];
	new pok: bool = parsed["ok"];
	new pa1: int = parsed["arr"][1];
	assert(px == -42);
	assert(_:py == _:1.25);
	assert(pok == false);
	assert(pa1 == 20);
	assert(json_type(parsed["n"]) == 0);

	// 7. Interop with 'any' and print()
	new dyn = { msg: "hello" };
	new dyn_j: json = dyn;
	new dm: string = dyn_j["msg"];
	assert(dm == "hello");

	// 8. Global JSON literal & mutation
	new gn: string = g_data["nama"];
	new gl: int = g_data["level"];
	new gt0: string = g_data["tags"][0];
	assert(gn == "Han");
	assert(gl == 10);
	assert(gt0 == "admin");
	g_data["level"] = 99;
	gl = g_data["level"];
	assert(gl == 99);

	// 9. Runtime contract for missing properties, null propagation, and non-object safety
	assert(json_type(data.tidak_ada) == 0);
	assert(json_type(data.tidak_ada.bersarang) == 0);
	assert(json_type(data.kosong.sub) == 0);
	new m_int: int = data.tidak_ada;
	new m_flt: float = data.tidak_ada;
	new m_bool: bool = data.tidak_ada;
	new m_str: string = data.tidak_ada;
	assert(m_int == 0);
	assert(_:m_flt == _:0.0);
	assert(m_bool == false);
	assert(m_str == "");
	assert(json_stringify(data.tidak_ada) == "null");
	// Inserting a new property via dot operator
	data.baru = 42;
	new baru_val: int = data.baru;
	assert(baru_val == 42);
	// Out-of-bounds array access returns null safely
	assert(json_type(data.hobi[99]) == 0);
	assert(json_type(data.hobi[-1]) == 0);
	// Mutating a null or non-object JSON value is a safe no-op
	new null_j: json = null;
	null_j.x = 123;
	assert(json_type(null_j.x) == 0);

	printf("%j | %s=%d | %%j=%j | ", u, u["nama"], u["umur"], u["nama"]);
	print("JSON basic OK\n");
}
