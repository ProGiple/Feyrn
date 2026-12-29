// test {"ref": "Paths (Linux)", "out": "x/y/z\n"}
import feyrn.io.Paths;
class Probe {
    main {
        Console.log <- Paths.joinAll <- ["x", "y", "z"];
    }
}
