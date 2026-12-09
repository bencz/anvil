      * expect: 'text-item' receives a numeric result: it must be numeric or numeric edited
      * The REMAINDER of DIVIDE is a numeric or numeric edited item.
       identification division.
       program-id. remainder-category.
       data division.
       working-storage section.
       01 a pic 99 value 17.
       01 q pic 99.
       01 text-item pic x(4).
       procedure division.
           divide 5 into a giving q remainder text-item.
           stop run.
