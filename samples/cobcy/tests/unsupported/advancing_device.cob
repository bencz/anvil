      * expect: ADVANCING 'my-console': its device is no printer channel (TOP, C01 to C12, CSP)
      * Only a printer channel's mnemonic name advances a WRITE.
       identification division.
       program-id. advancing-device.
       environment division.
       configuration section.
       special-names.
           console is my-console.
       input-output section.
       file-control.
           select print-file assign to "device.txt"
               organization is line sequential.
       data division.
       file section.
       fd print-file.
       01 print-line pic x(4).
       procedure division.
           open output print-file.
           write print-line after advancing my-console.
           close print-file.
           stop run.
