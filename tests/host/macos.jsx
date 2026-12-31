// Run from AE's File > Scripts > Run Script File in a new empty project.
// Keep the test composition for inspection. Undo once to remove the test items.
(function () {
    var root = new File($.fileName).parent.parent.parent;
    var manifest = new File(root.fsName + "/tools/spine-snapshots.txt");
    if (!app.project || app.project.numItems || app.project.file)
        throw new Error("Use a new empty project for this test.");
    if (!manifest.open("r")) throw new Error("Run the script from tests/host inside the repository.");
    var lines = manifest.read().split(/\r?\n/);
    manifest.close();
    var files = [];
    for (var i = 0; i < lines.length; ++i) {
        if (!lines[i]) continue;
        var version = lines[i].split(" ")[0];
        var dir = new Folder(root.fsName + "/SpineSampleProject/" + version + "/spineboy__export");
        var samples = dir.getFiles("spineboy*.skel");
        if (!samples.length) throw new Error("Missing samples for Spine " + version);
        files.push(samples[0]);
    }
    if (!files.length) throw new Error("Empty runtime manifest");
    app.beginUndoGroup("SpineAE macOS smoke");
    try {
        var comp = app.project.items.addComp("SpineAE smoke", 960, 540, 1, 3, 30);
        for (i = 0; i < files.length; ++i) {
            var footage = app.project.importFile(new ImportOptions(files[i]));
            if (!footage || footage.width !== 1 || footage.height !== 1)
                throw new Error("AEIO failed to import " + files[i].fsName);
        }
        var layer = comp.layers.addSolid([0,0,0], "SpineAE", 960, 540, 1);
        var effects = layer.property("ADBE Effect Parade");
        var names = ["SpineAE", "SpineAE View"];
        for (i = 0; i < names.length; ++i) {
            var fx = effects.addProperty(names[i]);
            if (!fx || fx.matchName !== names[i] || !fx.numProperties)
                throw new Error("Effect registration failed for " + names[i]);
        }
        comp.openInViewer();
    } finally {
        app.endUndoGroup();
    }
    alert("Imported " + files.length + " Spine versions. Both effects loaded. Check Window > SpineAE next.");
}());
