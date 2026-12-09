      * An ALL literal of digits moved to a numeric or numeric edited
      * item is its repeated number (the point where the receiver's is);
      * SPACE fills an edited item's characters.
       identification division.
       program-id. review-figurative.
       data division.
       working-storage section.
       01 scaled pic 9v99.
       01 packed pic 9(5) packed-decimal.
       01 binary-item pic 9(4) binary.
       01 edited pic zz9.99.
       procedure division.
           move all "1" to scaled.
           display "scaled " scaled.
           move all "12" to packed.
           display "packed " packed.
           move all "12" to binary-item.
           display "binary " binary-item.
           move all "7" to edited.
           display "edited [" edited "]".
           move spaces to edited.
           display "spaces [" edited "]".
           stop run.
