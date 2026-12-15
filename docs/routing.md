# Routage OSC

Le canal, la note et la vélocité sont des entiers. Les flottants de valeur entière sont acceptés. Les notes et vélocités vont de 0 à 127. La réception UDP écoute toutes les interfaces IPv4. Utiliser un réseau de confiance.

Les prises JSON stockent le temps en millisecondes, le numéro de note et la vélocité. Une vélocité nulle indique un relâchement. Un quatrième élément conserve la vélocité de relâchement si elle est non nulle.

## Extensions envisagées

Ces messages ne sont pas encore routés. Avant de coder les décodeurs, relever les arguments exacts sur Interface-Z, notamment les valeurs minimale, centrale et maximale du pitch bend.

| Adresse | Proposition |
|---|---|
| /OSCCTLCHG | Ligne de type CC avec canal, numéro de contrôleur et valeur 0–127. Un CC 36 reste indépendant de la note 36. |
| /OSCPITCHB | Une affectation par canal, sans numéro de note. Conserver les 14 bits en MIDI, centre 8192. Proposer en OSC la valeur brute ou normalisée autour de zéro. |
| /OSCAFTERT | Pression polyphonique, associée à la note. |
| /OSCAFTERC | Pression de canal, sans note. |
| /OSCPGMCHG | Changement de programme, sans vélocité. |
| /OSCSYSEXC | Données binaires, transmission explicite vers une destination choisie. |

Pour le CC et le pitch bend, conserver les valeurs reçues et leur horodatage dans les prises. Le rafraîchissement des jauges ne doit jamais créer de messages. Une position centrale de pitch bend ne doit être émise que sur réception ou action explicite.
