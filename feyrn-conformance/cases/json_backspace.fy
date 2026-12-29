// test {"ref": "FY-037", "out": "a\bb\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getString <- "{\"k\":\"a\\bb\"}", "k";
    }
}
