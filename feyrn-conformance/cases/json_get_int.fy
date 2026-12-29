// test {"ref": "§38 JSON", "out": "-42\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getInt <- "{\"n\":-42,\"flag\":true}", "n";
    }
}
