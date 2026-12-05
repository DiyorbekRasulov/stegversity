# the terminal recording in the README, made with vhs from charm:
#   make && vhs docs/demo.tape
# writes docs/cli.gif, run it from the top of the repo

Output docs/cli.gif
Set Shell bash
Set FontSize 18
Set Width 1200
Set Height 640
Set Padding 24
Set TypingSpeed 40ms

Hide
Type "export PATH=$PWD/build/release:$PATH && cd $(mktemp -d) && cp $OLDPWD/tests/fixtures/photo.bmp ." Enter
Type "clear" Enter
Show

Type "steg capacity --carrier photo.bmp" Enter
Sleep 1.5s
Type "steg encode --carrier photo.bmp --text 'meet at the north gate at noon' --output secret.bmp" Enter
Sleep 1.5s
Type "steg decode --carrier secret.bmp" Enter
Sleep 1.5s
Type "steg detect --carrier secret.bmp | tail -1" Enter
Sleep 2s
Type "echo example | steg encode --carrier photo.bmp --text 'meet at noon' --output keyed.bmp --encrypt --password-stdin --method match" Enter
Sleep 2s
Type "steg detect --carrier keyed.bmp | tail -1" Enter
Sleep 3s
