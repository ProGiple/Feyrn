// test {"ref": "FY-037", "out": "a\tb\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getString <- "{\"k\":\"a\\tb\"}", "k";
    }
}
