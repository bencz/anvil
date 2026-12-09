      * WRITE ADVANCING a mnemonic name: TOP and channel 1 the top of
      * the next page, CSP no advance (the line printed over the one
      * before), channels 2 to 12 the top of the page (with a warning).
       identification division.
       program-id. review-advancing-channels.
       environment division.
       configuration section.
       special-names.
           c01 is top-of-form
           csp is no-space
           c02 is channel-two.
       input-output section.
       file-control.
           select print-file assign to "channels.txt"
               organization is line sequential.
       data division.
       file section.
       fd print-file.
       01 print-line pic x(4).
       procedure division.
           open output print-file.
           write print-line from "AAAA" after advancing top-of-form.
           write print-line from "__" after advancing no-space.
           write print-line from "BBBB" after advancing 1 line.
           write print-line from "CCCC" after advancing channel-two.
           close print-file.
           stop run.
