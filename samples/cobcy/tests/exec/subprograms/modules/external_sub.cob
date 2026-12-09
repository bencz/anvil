      * A program compiled on its own (-no-main) and linked with the
      * programs that call it.
       identification division.
       program-id. external-sub.
       data division.
       linkage section.
       01 text-item pic x(10).
       procedure division using text-item.
           move "from module" to text-item.
           goback.
