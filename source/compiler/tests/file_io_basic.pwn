#include <console>
native bool:__test_fremove(const name[]) = fremove;

stock LoadConfigJson(path: string): json {
	return readFile(path);
}

main() {
	// 1. Write & read JSON directly (no json_parse/json_stringify boilerplate needed)
	new payload: json = {
		app: "PawnApp",
		version: 2,
		debug: true,
		tags: ["core", "io"]
	};
	new ok1: bool = writeFile("_test_io_tmp.json", payload);
	assert(ok1 == true);

	new jsonData: json = readFile("_test_io_tmp.json");
	new appName: string = jsonData.app;
	new ver: int = jsonData.version;
	new dbg: bool = jsonData.debug;
	new tag0: string = jsonData.tags[0];
	assert(appName == "PawnApp");
	assert(ver == 2);
	assert(dbg == true);
	assert(tag0 == "core");

	// 2. Re-assign existing json variable & function returning json
	jsonData = LoadConfigJson("_test_io_tmp.json");
	new tag1: string = jsonData.tags[1];
	assert(tag1 == "io");

	// 3. Owned JSON directly from readFile
	{
		new ownedJson: json<owned> = readFile("_test_io_tmp.json");
		new ov: int = ownedJson.version;
		assert(ov == 2);
	}

	// 4. .env file: raw string AND automatic parse to JSON object
	new envSrc: string = "# App config\nAPP_ENV=production\nPORT=7777\nDEBUG=true\nTITLE=\"My Server\"\nexport HOST=localhost # inline comment\n";
	new ok2: bool = writeFile("_test_io_tmp.env", envSrc);
	assert(ok2 == true);

	new envLoaded: string = readFile("_test_io_tmp.env");
	assert(envLoaded == envSrc);

	new envObj: json = readFile("_test_io_tmp.env");
	new envMode: string = envObj.APP_ENV;
	new envPort: int = envObj.PORT;
	new envDbg: bool = envObj.DEBUG;
	new envTitle: string = envObj.TITLE;
	new envHost: string = envObj.HOST;
	assert(envMode == "production");
	assert(envPort == 7777);
	assert(envDbg == true);
	assert(envTitle == "My Server");
	assert(envHost == "localhost");

	// 5. Plain .txt file with string literal and untyped 'any'
	writeFile("_test_io_tmp.txt", "Halo dari Pawn!");
	new raw = readFile("_test_io_tmp.txt");
	new rawStr: string = raw;
	assert(rawStr == "Halo dari Pawn!");

	// 6. Non-existent file returns empty string safely
	new missing: string = readFile("_does_not_exist_999.txt");
	assert(missing == "");

	// Clean up temporary files
	__test_fremove("_test_io_tmp.json");
	__test_fremove("_test_io_tmp.env");
	__test_fremove("_test_io_tmp.txt");

	print("File IO OK\n");
}
