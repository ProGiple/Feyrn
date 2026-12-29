// test {"ref": "§38 JSON", "out": "true\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getBool <- "{\"n\":-42,\"flag\":true}", "flag";
    }
}
