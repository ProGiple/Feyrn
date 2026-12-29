// test {"ref": "FY-037", "out": "🌍\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getString <- "{\"k\":\"\\ud83c\\udf0d\"}", "k";
    }
}
