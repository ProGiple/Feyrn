// test {"ref": "FY-037", "out": "a\fb\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getString <- "{\"k\":\"a\\fb\"}", "k";
    }
}
