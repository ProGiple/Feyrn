// test {"ref": "Paths (Linux)", "out": "a\n"}
import feyrn.io.Paths;
class Probe {
    main {
        Console.log <- Paths.parentDir <- "a/b";
    }
}
