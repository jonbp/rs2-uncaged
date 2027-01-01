/* Texts of the game that this program changes. There is no memory card here and no slot to put one
 * in, only a file with the saved games. So the menus speak of saving, loading and save slots. The
 * game's small font has no slash and no ampersand. Mods come later and may change these texts too. */
#include "mods.h"
#include <stdio.h>

typedef struct { const char *id; int line; const char *in[5]; } Text;       /* \n: the next line; an empty one stays as it is */
static const char *const languages[] = {"english", "french", "german", "italian", "spanish"};
static const Text texts[] = {
    {"GAME", 5, {"Save and Load", "Sauver et charger", "Speichern und Laden", "Salva e carica", "Guardar y cargar"}},
    {"MAIN_TEXT", 5, {"Save and Load", "Sauver et charger", "Speichern und Laden", "Salva e carica", "Guardar y cargar"}},
    {"GAME", 8, {"Quit Game", "Quitter le jeu", "Spiel beenden", "Esci dal gioco", "Salir del juego"}},            /* new lines: see quit.c */
    {"MAIN_TEXT", 8, {"Quit Game", "Quitter le jeu", "Spiel beenden", "Esci dal gioco", "Salir del juego"}},
    {"CARD_WARNING", 1, {
        "All Available Save Slots Are Full.\nDelete a save from your save file\nor start the program with another\nfile that has at least\n1 free block.",
        "Tous les emplacements sont pleins.\nSupprimez une sauvegarde de votre\nfichier ou utilisez un autre fichier\ndisposant d'au moins\nun bloc libre.",
        "Alle Speicherplätze sind voll.\nBitte einen Spielstand löschen\noder eine andere Speicherdatei\nmit mind. 1 freien Block\nbenutzen.",
        "Tutti gli slot sono pieni.\nCancellare un salvataggio dal file\no utilizzare un altro file\ncon almeno\n1 blocco libero.",
        "Todas las ranuras de guardado están\nllenas. Borra una partida del archivo\no utiliza otro archivo\ncon al menos 1 bloque\nde memoria libre."}},
    {"CARD_START", 0, {
        "Checking for available space in all\nSave Slots, Please Wait",
        "Recherche d'espace disponible dans les\nemplacements, veuillez patienter",
        "Überprüfe freien Platz in den\nSpeicherplätzen. Bitte Geduld",
        "Ricerca di spazio disponibile\nnegli slot in corso. Attendere",
        "Comprobando espacio disponible en las\nranuras de guardado."}},
    {"CARD_SEARCH", 0, {
        "Searching For Save Slots, Please Wait", "Recherche des emplacements", "Suche Speicherplätze, bitte Geduld",
        "Ricerca degli slot in corso.", "Buscando ranuras de guardado. Espera..."}},
    {"CARD_FOUND", 0, {"Save Slots Found :", "Emplacements trouvés :", "Speicherplätze gefunden:", "Slot di salvataggio trovati:", "Ranuras de guardado encontradas:"}},
    {"CARD_SLOT", 0, {"Save Slot ~P0~S", "Emplacement ~P0~S", "Speicherplatz ~P0~S\nSpeicherplatz ~P0~S", "Slot ~P0~S", "Ranura ~P0~S"}},
    {"CARD_SLOT2", 0, {"", "", "Speicherplatz ~P0~S", "", ""}},
    {"CARD_CAUTION", 0, {
        "Caution: Do not close\nthe game during save.", "\nNe pas quitter le jeu.", "Achtung. Spiel während\ndes Speicherns nicht beenden.",
        "Attenzione! Non chiudere\nil gioco. Salvataggio in corso.", "Precaución. No cierres\nel juego mientras guarda."}},
    {"CARD_ACCESS", 0, {"Accessing", "Accès à", "Zugriff auf", "Accesso a", "Accediendo a"}},
    {"CARD_FULL", 0, {
        "Save Slot is full. Please use a\nsave file with at least 1 free block",
        "Emplacement plein. Veuillez utiliser un\nfichier avec au moins un bloc disponible.",
        "Bitte Speicherdatei mit mind. 1 freien\nSpeicherblock benutzen.",
        "Slot pieno. Utilizzare un file\ncon almeno 1 blocco libero.",
        "La ranura está llena. Utiliza un archivo\ncon al menos 1 bloque de memoria libre."}},
    {"CARD_NONE", 0, {"No Save Slot Found", "Emplacement introuvable", "Kein Speicherplatz gefunden", "Nessuno slot trovato", "No se ha encontrado ninguna ranura"}},
    {"CARD_ERROR", 0, {"Error Accessing Save Slot", "Erreur accès à l'emplacement", "Fehler Lesen von Speicherplatz", "Errore di accesso allo slot", "Error al acceder a la ranura"}},
    {"CARD_NOSAVE", 0, {
        "Save Failed ! Check your save file", "\nVérifiez le fichier et réessayez.", "Speichern fehlgeschlagen. Bitte Speicherdatei",
        "Salvataggio fallito! Controllare il file", "No se ha podido guardar. Comprueba el\narchivo e inténtalo de nuevo."}},
    {"CARD_NOLOAD", 0, {
        "Load Failed ! Check your save file", "\nVérifiez le fichier et réessayez.", "Laden fehlgeschlagen. Bitte Speicherdatei",
        "\nil file e riprovare.", "No se ha podido cargar. Comprueba el\narchivo e inténtalo de nuevo."}},
    {"CARD_NOFORMAT", 0, {
        "Format Failed ! Try again or use a\nnew save file.", "Echec du formatage ! Réessayez ou utilisez\nun nouveau fichier.",
        "\nversuchen oder neue Speicherdatei benutzen.", "\nutilizzare un nuovo file.", "\nde nuevo o utiliza un archivo nuevo."}},
    {"CARD_GONE", 0, {"Error Save Slot Missing", "Erreur - Emplacement indisponible", "Fehler Speicherplatz fehlt", "Errore: slot non disponibile", "Error: ranura no disponible"}},
    {"CARD_FORMAT", 0, {"Save Slot is Unformatted", "Emplacement non formaté", "Speicherplatz nicht formatiert", "Slot non formattato", "La ranura no tiene formato"}},
    {"CARD_ABORT_FORMAT", 0, {"Format Aborted", "Formatage abandonné", "Formatieren abgebrochen", "Formattazione interrotta", "Formateo anulado"}},
    {"CARD_ABORT_SAVE", 0, {"Save Aborted", "Enregistrement abandonné", "Speichern abgebrochen", "Salvataggio interrotto", "Operación de guardar anulada"}},
    {"CARD_ABORT_LOAD", 0, {"Load Aborted", "Chargement abandonné", "Laden abgebrochen", "Caricamento interrotto", "Carga anulada"}},
    {"CARD_READ", 0, {"Loading", "Chargement en cours", "Lade Spielstand", "Caricamento in corso", "Cargando"}},
    {"CARD_WRITE", 0, {"Saving", "Enregistrement en cours", "Speichere Spielstand", "Salvataggio in corso", "Guardando"}},
    {"CARD_FORMATTING", 0, {"Formatting Save Slot", "Formatage de l'emplacement", "Formatiere Speicherplatz", "Formattazione dello slot in corso", "Formateando ranura"}},
    {"CARD_WRITE_NEW", 0, {"Saving NEW Game,"}},
};
void texts_init(void) {
    for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) for (int l = 0; l < 5; l++) {
        int line = texts[i].line;
        for (const char *t = texts[i].in[l]; t; line++) {
            const size_t n = strcspn(t, "\n"); char id[64], one[128];
            snprintf(id, sizeof id, "%s#%d", texts[i].id, line); snprintf(one, sizeof one, "%.*s", (int)n, t);
            if (n) modfiles_text(languages[l], id, one, TEXTS_OWN);
            t = t[n] ? t + n + 1 : NULL;
        }
    }
}
