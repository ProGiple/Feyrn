// test {"ref": "Regex", "out": "true\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Regex.contains <- "[0-9]+", "a42";
    }
}
