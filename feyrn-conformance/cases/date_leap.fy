// test {"ref": "FY-038", "out": "2024-02-29T00:00:00.000Z\n"}
import feyrn.util.*;
class Probe {
    main {
        dt: DateTime? = DateTime.parseIso <- "2024-02-29";
        if dt != null {
            Console.log <- dt.toIsoString;
        } else {
            Console.log <- "null";
        }
    }
}
