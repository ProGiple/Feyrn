// test {"ref": "FY-037", "out": "A\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getString <- "{\"k\":\"\\u0041\"}", "k";
    }
}
