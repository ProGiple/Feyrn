// test {"ref": "§35", "out": "true\nFeyrn\n1\n", "modes": ["vm", "fbc"]}
import feyrn.io.FarFile;
class Probe {
    main {
        far: FarFile = new FarFile;
        far.addText <- "note.txt", "Feyrn";
        Console.log <- far.save <- "sample.far";
        far.close;
        f: FarFile? = FarFile.open <- "sample.far";
        if f != null {
            Console.log <- f.readText <- "note.txt";
            Console.log <- f.entryCount;
            f.close;
        }
    }
}
