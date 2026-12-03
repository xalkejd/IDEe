INTEGRAZIONE WINDOWS - IDEe

Puoi registrare IDEe in due modi:

A) DAL PACCHETTO PORTATILE
1. Estrai l'intera cartella IDEe-windows in una posizione stabile (ad esempio C:\Apps\IDEe).
2. Nella cartella principale, quella che contiene bin\IDEe.exe, fai doppio clic su Register-IDEe.bat.

B) DIRETTAMENTE DALLA CARTELLA DEI SORGENTI
1. Compila il progetto: cmake --build build --parallel
2. Apri packaging\windows e fai doppio clic su Register-IDEe.bat.
   Lo script individua automaticamente build\bin\IDEe.exe.

La registrazione riguarda soltanto l'account Windows corrente e non richiede normalmente
privilegi amministrativi. IDEe viene aggiunto come alternativa in "Apri con" e nel menu
contestuale classico. Su Windows 11 la voce del menu contestuale potrebbe essere sotto
"Mostra altre opzioni".

La registrazione assegna anche l’icona di IDEe alle estensioni supportate, senza cambiare
l’applicazione predefinita che apre i file. Per rendere IDEe anche l’app predefinita, apri
Impostazioni > App > App predefinite > IDEe e scegli le estensioni desiderate.
Le icone precedenti vengono salvate in %LOCALAPPDATA%\IDEe e ripristinate da Unregister-IDEe.bat.

IMPORTANTE: se sposti la cartella dell'applicazione, esegui di nuovo Register-IDEe.bat.
Per rimuovere le voci create da IDEe, usa Unregister-IDEe.bat prima di eliminare la cartella.

Puoi trascinare uno o piu file sull'eseguibile o avviare da terminale:
  IDEe.exe "C:\Percorso con spazi\file.cpp" "C:\altro\main.py"

Il pacchetto portatile usa bin\IDEe.exe e i dati GTK in share\.
