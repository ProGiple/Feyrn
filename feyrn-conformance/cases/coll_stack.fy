// test {"ref": "§38 Collections", "out": "22\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        st = new Stack<int>;
        st.push <- 11;
        st.push <- 22;
        Console.log <- st.pop ?? -1;
    }
}
