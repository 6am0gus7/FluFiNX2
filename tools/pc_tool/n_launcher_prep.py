#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FluFiNX2 PC Prep — Drag-and-drop backup preparation tool for Switch 2.

Reuses the native C++ engine (nx2-prep) to inspect .nup/.nsp/.xci/.nsz backups,
auto-detect Direct Load vs LayeredFS and FAT32 vs exFAT, optionally repack large
Zstd NUP files to LZ4B (zero SD cache duplication), and extract LayeredFS titles
with zero 2x space peak on the SD card.
"""
from __future__ import annotations

import json
import locale
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import uuid
from dataclasses import dataclass, field
from typing import Any, Callable

# Support PySide6 (preferred) or PyQt6 seamlessly
try:
    from PySide6 import QtCore, QtGui, QtWidgets
    Signal = QtCore.Signal
    QT_BINDING = "PySide6"
except ImportError:
    try:
        from PyQt6 import QtCore, QtGui, QtWidgets
        Signal = QtCore.pyqtSignal
        QT_BINDING = "PyQt6"
    except ImportError as exc:
        raise SystemExit(
            "PySide6 or PyQt6 is required for the GUI.\n"
            "Install with: pip install PySide6\n"
            f"(Import error: {exc})"
        )

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import build_pc_tool  # noqa: E402
import mtp_backend  # noqa: E402
import sd_manager  # noqa: E402

STRINGS: dict[str, dict[str, str]] = {
    "es": {
        "app_title": "FluFiNX2 · PC Prep",
        "subtitle": "Arrastra tus backups (.nup, .nsp, .xci, .nsz o carpetas divididas) y prepáralos para tu Switch 2",
        "sd_label": "Destino (SD Switch 2):",
        "browse": "Elegir…",
        "refresh_sd": "Detectar SD / MTP",
        "fs_mode": "Sistema de archivos:",
        "fs_auto": "Auto",
        "keys_label": "prod.keys:",
        "keys_none": "No encontrado (solo necesario para NSP/XCI/NSZ)",
        "keys_pick": "Buscar…",
        "lz4b_label": "Optimizar Zstd → LZ4B:",
        "lz4b_auto": "Auto (>64 MiB, evita caché)",
        "lz4b_always": "Siempre",
        "lz4b_never": "Nunca (copia directa)",
        "auto_start": "Preparar automáticamente al arrastrar",
        "drop_title": "Arrastra aquí tus juegos (.nup / .nsp / .xci / .nsz o carpetas 00, 01…)",
        "drop_sub": "También puedes arrastrar updates y DLCs juntos: se emparejan automáticamente por Title ID",
        "add_files": "Añadir archivos…",
        "add_folder": "Añadir carpeta dividida…",
        "clear_done": "Limpiar completados",
        "clear_all": "Vaciar lista",
        "start_btn": "Preparar en SD",
        "cancel_btn": "Cancelar",
        "mode_auto": "Auto",
        "mode_direct": "Carga directa (SW2)",
        "mode_direct_sw1": "Carga directa (SW1)",
        "mode_layeredfs": "LayeredFS",
        "badge_direct": "CARGA DIRECTA · SW2",
        "badge_direct_sw1": "CARGA DIRECTA · SW1",
        "badge_layered": "LAYEREDFS",
        "reason_sw2_native": "Switch 2 nativo",
        "reason_sw1_direct": "Switch 1 64-bit (Direct)",
        "reason_sw1_direct_nsz": "Switch 1 64-bit (NSZ → NSP)",
        "reason_sw1_multiprogram": "Recopilatorio multi-programa",
        "reason_sw1_sparse": "Sección sparse (LayeredFS)",
        "reason_sw1_container": "Contenedor Switch 1",
        "reason_sw1_title_id": "Title ID Switch 1 (01…)",
        "reason_npdm_nvdrv": "Gráficos Switch 1 (nvdrv)",
        "reason_npdm_32bit": "Binario 32-bit",
        "zstd_savings": "Zstd >64 MiB ({count} arch., {size}) → LZ4B evita caché en SD",
        "status_pending": "Listo para preparar",
        "status_inspecting": "Analizando…",
        "status_done": "✓ Listo en SD",
        "status_error": "Error",
        "status_canceled": "Cancelado",
        "free_space": "Libre: {free} · Carpeta: {games}",
        "sd_space_bar": "SD: {used} ocupado · {free} disponible · {total} total ({pct:.1f}%)",
        "mtp_info": "Switch conectada por USB MTP · Carpeta: {games}",
        "mtp_fat32_tag": "MTP · USB (FAT32 <4 GiB)",
        "mtp_exfat_tag": "MTP · USB (exFAT)",
        "no_sd_warn": "Selecciona primero la tarjeta SD, una ruta MTP (mtp:/…) o una carpeta de destino.",
        "fs_fat32_tag": "FAT32 (divide <4 GiB)",
        "fs_exfat_tag": "{fs} (archivo único)",
        "detecting_sd": "Buscando SD / MTP…",
        "remove": "Quitar",
        "updates_attached": "+Update",
        "dlcs_attached": "+{n} DLC",
        "building_engine": "Compilando motor nativo nx2-prep…",
        "queue_empty": "No hay juegos pendientes en la cola.",
        "all_done_msg": "Preparación completada: {ok} juego(s) listo(s) en la SD.",
        "tab_prepare": "Preparar e instalar",
        "tab_installed": "Juegos instalados",
        "inst_refresh": "Actualizar",
        "inst_scanning": "Escaneando juegos instalados…",
        "inst_empty": "No se encontraron juegos instalados en este destino.",
        "inst_select_sd": "Selecciona una SD o Switch por MTP arriba y pulsa Actualizar.",
        "inst_summary": "{n} juego(s) · {size}",
        "inst_cache_note": " · Caché content/: {n} carp.",
        "inst_filter_all": "Todos",
        "inst_search_ph": "Filtrar por nombre, archivo o Title ID…",
        "inst_delete": "Eliminar",
        "inst_deleting": "Eliminando {title}…",
        "inst_deleted_msg": "Eliminado: {title}\n\nPartidas guardadas conservadas intactas.",
        "inst_save_badge": "PARTIDA PROTEGIDA",
        "inst_lz4b_badge": "LZ4B",
        "inst_donor_badge": "ACTIVO EN DONANTE",
        "inst_cache_excl": "+{n} caché ({size})",
        "inst_saves_footer": "Las partidas guardadas (save/, lfs-save/ y .donor-saves/) están protegidas y nunca se borran.",
        "inst_blocked_donor_saves": "Abre FluFiNX2 una vez en la consola para restaurar los datos del donante antes de borrar este juego.",
        "inst_confirm_title": "Confirmar eliminación",
        "inst_confirm_body": "¿Eliminar «{title}» ({size}) de la Switch?\n\nSe eliminarán:\n{del_list}\n\n{save_note}",
        "inst_confirm_saves_kept": "✓ Partidas guardadas que se conservarán intactas:\n{save_list}",
        "inst_confirm_no_saves": "✓ Las partidas guardadas nunca se modifican ni eliminan.",
        "edit_btn": "Editar",
        "edit_dialog_title": "Editar título y carátula",
        "edit_title_label": "Título en FluFiNX2:",
        "edit_title_direct_note": "En Carga directa (.nup), FluFiNX2 lee el título del archivo; aquí puedes cambiar la carátula.",
        "edit_cover_label": "Carátula (256×256 JPEG):",
        "edit_choose_cover": "Elegir imagen…",
        "edit_reset_cover": "Restaurar original",
        "edit_cover_filter": "Imágenes (*.png *.jpg *.jpeg *.webp *.bmp)",
        "edit_save": "Guardar",
        "edit_cancel": "Cancelar",
        "edit_saving": "Guardando metadatos de {title}…",
        "edit_saved_msg": "Título y carátula actualizados en la Switch.",
        "edit_cover_invalid": "No se pudo leer la imagen seleccionada.",
        "edit_icon_tooltip": "Clic para cambiar título y carátula",
        "edit_drop_hint": "Puedes elegir o arrastrar una imagen (.png / .jpg / .webp)",
    },
    "en": {
        "app_title": "FluFiNX2 · PC Prep",
        "subtitle": "Drop your backups (.nup, .nsp, .xci, .nsz or split folders) and prepare them for Switch 2",
        "sd_label": "Target (Switch 2 SD):",
        "browse": "Browse…",
        "refresh_sd": "Detect SD / MTP",
        "fs_mode": "Filesystem:",
        "fs_auto": "Auto",
        "keys_label": "prod.keys:",
        "keys_none": "Not found (only needed for NSP/XCI/NSZ)",
        "keys_pick": "Browse…",
        "lz4b_label": "Optimize Zstd → LZ4B:",
        "lz4b_auto": "Auto (>64 MiB, zero cache)",
        "lz4b_always": "Always",
        "lz4b_never": "Never (raw copy)",
        "auto_start": "Auto-start when files are dropped",
        "drop_title": "Drop games here (.nup / .nsp / .xci / .nsz or split 00, 01… folders)",
        "drop_sub": "You can also drop updates and DLCs together — they are paired automatically by Title ID",
        "add_files": "Add files…",
        "add_folder": "Add split folder…",
        "clear_done": "Clear finished",
        "clear_all": "Clear all",
        "start_btn": "Prepare to SD",
        "cancel_btn": "Cancel",
        "mode_auto": "Auto",
        "mode_direct": "Direct Load (SW2)",
        "mode_direct_sw1": "Direct Load (SW1)",
        "mode_layeredfs": "LayeredFS",
        "badge_direct": "DIRECT LOAD · SW2",
        "badge_direct_sw1": "DIRECT LOAD · SW1",
        "badge_layered": "LAYEREDFS",
        "reason_sw2_native": "Native Switch 2",
        "reason_sw1_direct": "Switch 1 64-bit (Direct)",
        "reason_sw1_direct_nsz": "Switch 1 64-bit (NSZ → NSP)",
        "reason_sw1_multiprogram": "Multi-program collection",
        "reason_sw1_sparse": "Sparse section (LayeredFS)",
        "reason_sw1_container": "Switch 1 container",
        "reason_sw1_title_id": "Switch 1 Title ID (01…)",
        "reason_npdm_nvdrv": "Switch 1 graphics (nvdrv)",
        "reason_npdm_32bit": "32-bit binary",
        "zstd_savings": "Zstd >64 MiB ({count} files, {size}) → LZ4B avoids SD cache",
        "status_pending": "Ready to prepare",
        "status_inspecting": "Inspecting…",
        "status_done": "✓ Ready on SD",
        "status_error": "Error",
        "status_canceled": "Canceled",
        "free_space": "Free: {free} · Folder: {games}",
        "sd_space_bar": "SD: {used} used · {free} free · {total} total ({pct:.1f}%)",
        "mtp_info": "Switch connected over USB MTP · Folder: {games}",
        "mtp_fat32_tag": "MTP · USB (FAT32-safe <4 GiB)",
        "mtp_exfat_tag": "MTP · USB (exFAT)",
        "no_sd_warn": "Please select your Switch 2 SD card, MTP target (mtp:/…), or output folder first.",
        "fs_fat32_tag": "FAT32 (auto-split <4 GiB)",
        "fs_exfat_tag": "{fs} (single file)",
        "detecting_sd": "Detecting SD / MTP…",
        "remove": "Remove",
        "updates_attached": "+Update",
        "dlcs_attached": "+{n} DLC",
        "building_engine": "Building native nx2-prep engine…",
        "queue_empty": "No pending games in queue.",
        "all_done_msg": "Preparation finished: {ok} game(s) ready on SD.",
        "tab_prepare": "Prepare & Install",
        "tab_installed": "Installed Games",
        "inst_refresh": "Refresh",
        "inst_scanning": "Scanning installed games…",
        "inst_empty": "No installed games found on this target.",
        "inst_select_sd": "Select an SD card or Switch MTP target above and click Refresh.",
        "inst_summary": "{n} game(s) · {size}",
        "inst_cache_note": " · content/ cache: {n} dirs",
        "inst_filter_all": "All",
        "inst_search_ph": "Filter by title, filename, or Title ID…",
        "inst_delete": "Delete",
        "inst_deleting": "Deleting {title}…",
        "inst_deleted_msg": "Deleted: {title}\n\nSaved data was preserved untouched.",
        "inst_save_badge": "SAVE PROTECTED",
        "inst_lz4b_badge": "LZ4B",
        "inst_donor_badge": "MOUNTED IN DONOR",
        "inst_cache_excl": "+{n} cache ({size})",
        "inst_saves_footer": "Saved data (save/, lfs-save/, and .donor-saves/) is protected and never deleted.",
        "inst_blocked_donor_saves": "Open FluFiNX2 once on the console to restore donor saves before deleting this game.",
        "inst_confirm_title": "Confirm deletion",
        "inst_confirm_body": "Delete “{title}” ({size}) from the Switch?\n\nWill be removed:\n{del_list}\n\n{save_note}",
        "inst_confirm_saves_kept": "✓ Saved data preserved untouched:\n{save_list}",
        "inst_confirm_no_saves": "✓ Saved data is never modified or deleted.",
        "edit_btn": "Edit",
        "edit_dialog_title": "Edit title & cover art",
        "edit_title_label": "Title in FluFiNX2:",
        "edit_title_direct_note": "For Direct Load (.nup), FluFiNX2 reads the title from the archive; you can still customize its cover art here.",
        "edit_cover_label": "Cover art (256×256 JPEG):",
        "edit_choose_cover": "Choose image…",
        "edit_reset_cover": "Restore original",
        "edit_cover_filter": "Images (*.png *.jpg *.jpeg *.webp *.bmp)",
        "edit_save": "Save",
        "edit_cancel": "Cancel",
        "edit_saving": "Saving metadata for {title}…",
        "edit_saved_msg": "Title and cover art updated on Switch.",
        "edit_cover_invalid": "Could not load the selected image.",
        "edit_icon_tooltip": "Click to edit title and cover art",
        "edit_drop_hint": "Choose or drag an image (.png / .jpg / .webp)",
    },
    "pt": {
        "app_title": "FluFiNX2 · PC Prep",
        "subtitle": "Arraste seus backups (.nup, .nsp, .xci, .nsz ou pastas divididas) e prepare para o Switch 2",
        "sd_label": "Destino (SD Switch 2):",
        "browse": "Escolher…",
        "refresh_sd": "Detectar SD / MTP",
        "fs_mode": "Sistema de arquivos:",
        "fs_auto": "Auto",
        "keys_label": "prod.keys:",
        "keys_none": "Não encontrado (necessário apenas para NSP/XCI/NSZ)",
        "keys_pick": "Procurar…",
        "lz4b_label": "Otimizar Zstd → LZ4B:",
        "lz4b_auto": "Auto (>64 MiB, sem cache)",
        "lz4b_always": "Sempre",
        "lz4b_never": "Nunca (cópia direta)",
        "auto_start": "Preparar automaticamente ao arrastar",
        "drop_title": "Arraste seus jogos aqui (.nup / .nsp / .xci / .nsz ou pastas 00, 01…)",
        "drop_sub": "Você também pode arrastar updates e DLCs juntos — são pareados automaticamente por Title ID",
        "add_files": "Adicionar arquivos…",
        "add_folder": "Adicionar pasta dividida…",
        "clear_done": "Limpar concluídos",
        "clear_all": "Limpar lista",
        "start_btn": "Preparar no SD",
        "cancel_btn": "Cancelar",
        "mode_auto": "Auto",
        "mode_direct": "Loader direto (SW2)",
        "mode_direct_sw1": "Loader direto (SW1)",
        "mode_layeredfs": "LayeredFS",
        "badge_direct": "LOADER DIRETO · SW2",
        "badge_direct_sw1": "LOADER DIRETO · SW1",
        "badge_layered": "LAYEREDFS",
        "reason_sw2_native": "Switch 2 nativo",
        "reason_sw1_direct": "Switch 1 64-bit (Direto)",
        "reason_sw1_direct_nsz": "Switch 1 64-bit (NSZ → NSP)",
        "reason_sw1_multiprogram": "Coletânea multi-programa",
        "reason_sw1_sparse": "Seção sparse (LayeredFS)",
        "reason_sw1_container": "Contêiner Switch 1",
        "reason_sw1_title_id": "Title ID Switch 1 (01…)",
        "reason_npdm_nvdrv": "Gráficos Switch 1 (nvdrv)",
        "reason_npdm_32bit": "Binário 32-bit",
        "zstd_savings": "Zstd >64 MiB ({count} arqs., {size}) → LZ4B evita cache no SD",
        "status_pending": "Pronto para preparar",
        "status_inspecting": "Analisando…",
        "status_done": "✓ Pronto no SD",
        "status_error": "Erro",
        "status_canceled": "Cancelado",
        "free_space": "Livre: {free} · Pasta: {games}",
        "sd_space_bar": "SD: {used} usado · {free} livre · {total} total ({pct:.1f}%)",
        "mtp_info": "Switch conectado via USB MTP · Pasta: {games}",
        "mtp_fat32_tag": "MTP · USB (FAT32 <4 GiB)",
        "mtp_exfat_tag": "MTP · USB (exFAT)",
        "no_sd_warn": "Selecione primeiro o cartão SD, um destino MTP (mtp:/…) ou uma pasta de destino.",
        "fs_fat32_tag": "FAT32 (divide <4 GiB)",
        "fs_exfat_tag": "{fs} (arquivo único)",
        "detecting_sd": "Procurando SD / MTP…",
        "remove": "Remover",
        "updates_attached": "+Update",
        "dlcs_attached": "+{n} DLC",
        "building_engine": "Compilando motor nativo nx2-prep…",
        "queue_empty": "Nenhum jogo pendente na fila.",
        "all_done_msg": "Preparação concluída: {ok} jogo(s) pronto(s) no SD.",
        "tab_prepare": "Preparar e instalar",
        "tab_installed": "Jogos instalados",
        "inst_refresh": "Atualizar",
        "inst_scanning": "Verificando jogos instalados…",
        "inst_empty": "Nenhum jogo instalado encontrado neste destino.",
        "inst_select_sd": "Selecione um cartão SD ou Switch via MTP acima e clique em Atualizar.",
        "inst_summary": "{n} jogo(s) · {size}",
        "inst_cache_note": " · Cache content/: {n} pastas",
        "inst_filter_all": "Todos",
        "inst_search_ph": "Filtrar por nome, arquivo ou Title ID…",
        "inst_delete": "Excluir",
        "inst_deleting": "Excluindo {title}…",
        "inst_deleted_msg": "Excluído: {title}\n\nOs saves foram preservados intactos.",
        "inst_save_badge": "SAVE PROTEGIDO",
        "inst_lz4b_badge": "LZ4B",
        "inst_donor_badge": "ATIVO NO DOADOR",
        "inst_cache_excl": "+{n} cache ({size})",
        "inst_saves_footer": "Os saves (save/, lfs-save/ e .donor-saves/) são protegidos e nunca são excluídos.",
        "inst_blocked_donor_saves": "Abra o FluFiNX2 uma vez no console para restaurar os saves do doador antes de excluir este jogo.",
        "inst_confirm_title": "Confirmar exclusão",
        "inst_confirm_body": "Excluir “{title}” ({size}) do Switch?\n\nSerá removido:\n{del_list}\n\n{save_note}",
        "inst_confirm_saves_kept": "✓ Saves preservados intactos:\n{save_list}",
        "inst_confirm_no_saves": "✓ Os saves nunca são modificados ou excluídos.",
        "edit_btn": "Editar",
        "edit_dialog_title": "Editar título e capa",
        "edit_title_label": "Título no FluFiNX2:",
        "edit_title_direct_note": "No Loader direto (.nup), o FluFiNX2 lê o título do arquivo; você ainda pode trocar a capa aqui.",
        "edit_cover_label": "Capa (256×256 JPEG):",
        "edit_choose_cover": "Escolher imagem…",
        "edit_reset_cover": "Restaurar original",
        "edit_cover_filter": "Imagens (*.png *.jpg *.jpeg *.webp *.bmp)",
        "edit_save": "Salvar",
        "edit_cancel": "Cancelar",
        "edit_saving": "Salvando metadados de {title}…",
        "edit_saved_msg": "Título e capa atualizados no Switch.",
        "edit_cover_invalid": "Não foi possível abrir a imagem selecionada.",
        "edit_icon_tooltip": "Clique para editar título e capa",
        "edit_drop_hint": "Escolha ou arraste uma imagem (.png / .jpg / .webp)",
    },
}

# Backend stage / error / donor-requirement translations (handles both PT strings from
# sw1_container.cpp on origin/main and EN stage labels from nx2_prep.cpp).
_BACKEND_PHRASES: list[tuple[str, str, str]] = [
    # (Portuguese, English, Spanish) — longest/most specific first!
    ("Aplicando Update (RomFS em partes, FAT32)", "Applying Update (split RomFS, FAT32)", "Aplicando actualización (RomFS dividido, FAT32)"),
    ("Aplicando Update (RomFS)", "Applying Update (RomFS)", "Aplicando actualización (RomFS)"),
    ("Extraindo RomFS (Update, em partes, FAT32)", "Extracting RomFS (Update, split, FAT32)", "Extrayendo RomFS (actualización, dividido, FAT32)"),
    ("Extraindo RomFS (Update)", "Extracting RomFS (Update)", "Extrayendo RomFS (actualización)"),
    ("Extraindo RomFS (em partes, FAT32)", "Extracting RomFS (split, FAT32)", "Extrayendo RomFS (dividido, FAT32)"),
    ("Extraindo RomFS (FAT32)", "Extracting RomFS (FAT32)", "Extrayendo RomFS (FAT32)"),
    ("Extraindo RomFS", "Extracting RomFS", "Extrayendo RomFS"),
    ("Extraindo ExeFS (Update)", "Extracting ExeFS (Update)", "Extrayendo ExeFS (actualización)"),
    ("Extraindo ExeFS (", "Extracting ExeFS (", "Extrayendo ExeFS ("),
    ("Extraindo ExeFS", "Extracting ExeFS", "Extrayendo ExeFS"),
    ("Extraindo overlay compartilhado do Program 0", "Extracting shared Program 0 overlay", "Extrayendo overlay compartido de Program 0"),
    ("Descomprimindo Base (NSZ)", "Decompressing Base (NSZ)", "Descomprimiendo base (NSZ)"),
    ("Descomprimindo Update (NSZ)", "Decompressing Update (NSZ)", "Descomprimiendo actualización (NSZ)"),
    ("Descomprimindo update NSZ → NSP", "Decompressing update NSZ → NSP", "Descomprimiendo actualización NSZ → NSP"),
    ("Descomprimindo DLC NSZ → NSP", "Decompressing DLC NSZ → NSP", "Descomprimiendo DLC NSZ → NSP"),
    ("Descomprimindo NSZ → NSP", "Decompressing NSZ → NSP", "Descomprimiendo NSZ → NSP"),
    ("Descomprimindo NSZ", "Decompressing NSZ", "Descomprimiendo NSZ"),
    ("Copiando contêiner Switch 1 Direto", "Copying Switch 1 Direct container", "Copiando juego Switch 1 Direct"),
    ("Copiando update Switch 1", "Copying Switch 1 update", "Copiando actualización Switch 1"),
    ("Copiando DLC Switch 1", "Copying Switch 1 DLC", "Copiando DLC Switch 1"),
    ("Switch 1 Direto pronto", "Switch 1 Direct ready", "Switch 1 Direct listo"),
    ("Extração de DLC concluída", "DLC extraction complete", "Extracción de DLC completada"),
    ("Extraindo DLC", "Extracting DLC", "Extrayendo DLC"),
    ("DLC já extraído", "DLC already extracted", "DLC ya extraído"),
    ("DLC extraído", "DLC extracted", "DLC extraído"),
    ("Jogo já extraído; pronto para iniciar", "Game already extracted; ready to launch", "Juego ya extraído; listo para iniciar"),
    ("Extração concluída", "Extraction complete", "Extracción completada"),
    ("Copiando NUP (dividido FAT32)", "Copying NUP (FAT32 split)", "Copiando NUP (dividido FAT32)"),
    ("Copiando NUP", "Copying NUP", "Copiando NUP"),
    ("Reempacotando NUP para LZ4B (dividido FAT32)", "Repacking NUP to LZ4B (FAT32 split)", "Reempaquetando NUP a LZ4B (dividido FAT32)"),
    ("Reempacotando NUP para LZ4B", "Repacking NUP to LZ4B", "Reempaquetando NUP a LZ4B"),
    ("Extraindo ExeFS (LayeredFS)", "Extracting ExeFS (LayeredFS)", "Extrayendo ExeFS (LayeredFS)"),
    ("Extraindo RomFS (dividido FAT32)", "Extracting RomFS (FAT32 split)", "Extrayendo RomFS (dividido FAT32)"),
    ("Extraindo RomFS (LayeredFS)", "Extracting RomFS (LayeredFS)", "Extrayendo RomFS (LayeredFS)"),
    ("Extração LayeredFS concluída", "LayeredFS extraction complete", "Extracción LayeredFS completada"),
    ("Já extraído; reutilizando", "Already extracted; reusing", "Ya extraído; reutilizando"),
    ("Coloque prod.keys em /switch/prod.keys", "Place prod.keys in /switch/prod.keys", "Coloca prod.keys en /switch/prod.keys"),
    ("prod.keys não encontrado", "prod.keys not found", "prod.keys no encontrado"),
    ("prod.keys sem header_key", "prod.keys missing header_key", "prod.keys no contiene header_key"),
    ("Nenhum NCA válido (verifique prod.keys)", "No valid NCA found (check prod.keys)", "No se encontró ningún NCA válido (revisa prod.keys)"),
    ("NCA/NCZ de programa não encontrado (verifique se é o jogo base e se prod.keys está completo)",
     "Program NCA/NCZ not found (verify base game and prod.keys)",
     "NCA/NCZ de programa no encontrado (comprueba el juego base y prod.keys)"),
    ("Chave do NCA ausente em prod.keys (titlekek/key_area_key_application)",
     "NCA key missing from prod.keys (titlekek/key_area_key_application)",
     "Falta la clave del NCA en prod.keys (titlekek/key_area_key_application)"),
    ("Chave do update ausente em prod.keys (titlekek/key_area_key_application)",
     "Update key missing from prod.keys (titlekek/key_area_key_application)",
     "Falta la clave de la actualización en prod.keys (titlekek/key_area_key_application)"),
    ("Este DLC é de outro jogo", "This DLC belongs to another game", "Este DLC pertenece a otro juego"),
    ("DLC compactado (NSZ/NCZ) ainda não é suportado: use o NSP do DLC",
     "Compressed DLC (NSZ/NCZ) is not supported yet: use the DLC NSP",
     "DLC comprimido (NSZ/NCZ) aún no compatible: usa el NSP del DLC"),
    ("Tabela PFS0 inválida", "Invalid PFS0 table", "Tabla PFS0 no válida"),
    ("Cabeçalho XCI inválido", "Invalid XCI header", "Cabecera XCI no válida"),
    ("Partição raiz HFS0 inválida", "Invalid HFS0 root partition", "Partición raíz HFS0 no válida"),
    ("Partição secure não encontrada no XCI", "Secure partition not found in XCI", "Partición secure no encontrada en el XCI"),
    ("Arquivo muito pequeno", "File is too small", "Archivo demasiado pequeño"),
    ("Falha ao gravar no SD (espaço insuficiente ou limite FAT32?)",
     "Failed to write to SD card (out of space or FAT32 limit?)",
     "Error al escribir en la SD (¿sin espacio o límite FAT32?)"),
    ("Falha ao gravar romfs.bin (cartão cheio?)",
     "Failed to write romfs.bin (disk full?)",
     "Error al escribir romfs.bin (¿sin espacio?)"),
    ("Failed to load prod.keys:", "Failed to load prod.keys:", "Error al cargar prod.keys:"),
    ("Failed to read container metadata:", "Failed to read container metadata:", "Error al leer metadatos:"),
    ("prod.keys is required to inspect NSP/NSZ/XCI files (pass --keys or place in ~/.switch/prod.keys)",
     "prod.keys is required to inspect NSP/NSZ/XCI files (select prod.keys above or connect Switch MTP)",
     "Se necesita prod.keys para inspeccionar archivos NSP/NSZ/XCI (selecciona prod.keys arriba o conecta la Switch por MTP)"),
    (" arqs", " files", " archs"),
    # Donor requirements line (format_sw1_donor_reqs)
    ("Requer: ", "Requires: ", "Requiere: "),
    ("Switch 2 (Nativo)", "Switch 2 (Native)", "Switch 2 (Nativo)"),
    ("SW1 32-bit", "32-bit SW1", "SW1 32-bit"),
    ("64-bit antigo (36-bit / 2017)", "64-bit Old (36-bit / 2017)", "64-bit antiguo (36-bit / 2017)"),
    (" · Especial: ", " · Special: ", " · Especial: "),
    (" · Save ", " · Save ", " · Guardado "),
]


def localize_backend_text(text: str, lang: str) -> str:
    """Translates backend progress/error/donor strings cleanly into pt / en / es."""
    if not text:
        return text
    target_idx = 0 if lang == "pt" else (2 if lang == "es" else 1)
    out = text
    for triple in _BACKEND_PHRASES:
        target = triple[target_idx]
        for src_idx, src in enumerate(triple):
            if src_idx != target_idx and src != target and src in out:
                out = out.replace(src, target)
    return out


def default_lang() -> str:
    loc = (locale.getlocale()[0] or os.environ.get("LANG", "")).lower()
    if loc.startswith("es"):
        return "es"
    if loc.startswith("pt"):
        return "pt"
    return "en"


def default_settings_path() -> pathlib.Path:
    override = os.environ.get("N_LAUNCHER_PREP_CONFIG", "").strip()
    if override:
        return pathlib.Path(override)
    if os.name == "nt":
        base = pathlib.Path(os.environ.get("APPDATA") or (pathlib.Path.home() / "AppData" / "Roaming"))
    elif sys.platform == "darwin":
        base = pathlib.Path.home() / "Library" / "Application Support"
    else:
        base = pathlib.Path(os.environ.get("XDG_CONFIG_HOME") or (pathlib.Path.home() / ".config"))
    return base / "flufinx2-prep" / "settings.json"


def load_gui_settings(path: pathlib.Path | None = None) -> dict[str, Any]:
    cfg_path = path or default_settings_path()
    try:
        if cfg_path.is_file():
            data = json.loads(cfg_path.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                return data
    except Exception:
        pass
    return {}


def save_gui_settings(data: dict[str, Any], path: pathlib.Path | None = None) -> None:
    cfg_path = path or default_settings_path()
    try:
        cfg_path.parent.mkdir(parents=True, exist_ok=True)
        tmp = cfg_path.with_suffix(".tmp")
        tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        os.replace(tmp, cfg_path)
    except Exception:
        pass


def human_size(n: int) -> str:
    units = ("B", "KB", "MB", "GB", "TB")
    v = float(max(0, n))
    for u in units:
        if v < 1024.0 or u == units[-1]:
            return f"{v:.1f} {u}" if u in ("GB", "TB") else f"{v:.0f} {u}"
        v /= 1024.0
    return f"{n} B"


def _is_likely_switch_target(target: str) -> bool:
    t = target.strip()
    if not t:
        return False
    if mtp_backend.is_mtp_uri(t):
        return True
    p = pathlib.Path(t)
    try:
        return p.is_dir() and ((p / "switch").is_dir() or (p / "Nintendo").is_dir())
    except OSError:
        return False


def detect_sd_candidates() -> list[pathlib.Path]:
    """Finds likely mounted Switch SD card roots on Linux/Windows/macOS."""
    candidates: list[pathlib.Path] = []
    if os.name == "nt":
        import ctypes
        bitmask = ctypes.windll.kernel32.GetLogicalDrives()
        for idx in range(2, 26):  # C:..Z:
            if bitmask & (1 << idx):
                drive = pathlib.Path(f"{chr(ord('A') + idx)}:\\")
                dtype = ctypes.windll.kernel32.GetDriveTypeW(str(drive))
                if dtype == 2 or (drive / "switch").is_dir():  # DRIVE_REMOVABLE or has switch/
                    candidates.append(drive)
    elif sys.platform == "darwin":
        vols = pathlib.Path("/Volumes")
        if vols.is_dir():
            for child in sorted(vols.iterdir()):
                if child.is_dir() and child.name != "Macintosh HD":
                    candidates.append(child)
    else:
        user = os.environ.get("USER", "")
        removable_roots = [
            pathlib.Path(f"/run/media/{user}"),
            pathlib.Path(f"/media/{user}"),
            pathlib.Path("/media"),
        ]
        seen: set[pathlib.Path] = set()
        for r in removable_roots:
            if not r.is_dir():
                continue
            try:
                for child in sorted(r.iterdir()):
                    if child.is_dir() and child not in seen:
                        seen.add(child)
                        candidates.append(child)
            except PermissionError:
                pass
        # /mnt often holds permanent internal PC disks (NTFS/ext4); only auto-include mounts
        # that actually look like a Switch SD card (users can still pick any path via Browse).
        mnt_root = pathlib.Path("/mnt")
        if mnt_root.is_dir():
            try:
                for child in sorted(mnt_root.iterdir()):
                    if child.is_dir() and child not in seen:
                        if (child / "switch").is_dir() or (child / "Nintendo").is_dir():
                            seen.add(child)
                            candidates.append(child)
            except PermissionError:
                pass
    # Sort so drives containing a "switch" folder come first
    candidates.sort(key=lambda p: (not (p / "switch").is_dir(), str(p)))
    return candidates


def is_split_folder(p: pathlib.Path) -> bool:
    if not p.is_dir():
        return False
    try:
        for child in p.iterdir():
            if child.is_file() and len(child.name) >= 2 and child.name.isdigit():
                return True
    except PermissionError:
        pass
    return False


def is_supported_input(p: pathlib.Path) -> bool:
    if p.is_dir():
        return is_split_folder(p)
    if not p.is_file():
        return False
    low = p.name.lower()
    if low.endswith((".nup", ".nsp", ".xci", ".nsz")):
        return True
    # Split sibling like Game.nup.00
    parts = low.rsplit(".", 1)
    if len(parts) == 2 and len(parts[1]) >= 2 and parts[1].isdigit():
        return parts[0].endswith((".nup", ".nsp", ".xci", ".nsz"))
    return False


@dataclass
class QueueItem:
    path: pathlib.Path
    info: dict[str, Any] = field(default_factory=dict)
    icon_path: pathlib.Path | None = None
    custom_title: str = ""
    custom_icon_path: pathlib.Path | None = None
    mode_override: str = "auto"  # "auto" | "direct" | "layeredfs"
    program_nca: str = ""        # non-empty when targeting a sub-program of a multi-program NSP
    program_index: int = -1
    update_path: pathlib.Path | None = None
    update_version: str = ""
    dlc_paths: list[pathlib.Path] = field(default_factory=list)
    status: str = "pending"  # "pending" | "working" | "done" | "error" | "canceled"
    status_detail: str = ""
    progress: float = 0.0
    mbps: float = 0.0

    def effective_mode(self) -> str:
        if self.mode_override != "auto":
            return self.mode_override
        return str(self.info.get("recommended_mode", "direct"))

    def effective_title(self) -> str:
        return self.custom_title or str(self.info.get("title") or self.path.name)

    def effective_icon_path(self) -> pathlib.Path | None:
        if self.custom_icon_path and self.custom_icon_path.is_file():
            return self.custom_icon_path
        return self.icon_path


def prepare_cover_jpeg_from_image(img: QtGui.QImage, dst_path: pathlib.Path, size: int = 256) -> bool:
    """Converts a QImage into a square 256x256 JPEG cover for FluFiNX2."""
    if img.isNull():
        return False
    w, h = img.width(), img.height()
    if w <= 0 or h <= 0:
        return False
    side = min(w, h)
    if w != h:
        x = (w - side) // 2
        y = (h - side) // 2
        img = img.copy(x, y, side, side)
    if img.width() != size or img.height() != size:
        img = img.scaled(
            size,
            size,
            QtCore.Qt.AspectRatioMode.IgnoreAspectRatio,
            QtCore.Qt.TransformationMode.SmoothTransformation,
        )
    if img.hasAlphaChannel():
        canvas = QtGui.QImage(size, size, QtGui.QImage.Format.Format_RGB32)
        canvas.fill(QtCore.Qt.GlobalColor.black)
        painter = QtGui.QPainter(canvas)
        painter.drawImage(0, 0, img)
        painter.end()
        img = canvas
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    return bool(img.save(str(dst_path), "JPG", 90))


def prepare_cover_jpeg(src_path: pathlib.Path, dst_path: pathlib.Path, size: int = 256) -> bool:
    """Converts any Qt-supported image file into a square 256x256 JPEG cover for FluFiNX2."""
    return prepare_cover_jpeg_from_image(QtGui.QImage(str(src_path)), dst_path, size)


def _extract_local_paths_from_mime(mime: QtCore.QMimeData | None) -> list[pathlib.Path]:
    """Extracts local file paths from QMimeData across X11, Wayland (KDE/GNOME), Windows and macOS."""
    if mime is None:
        return []
    out: list[pathlib.Path] = []
    seen: set[str] = set()

    def _add_url(u: QtCore.QUrl) -> None:
        if u.isLocalFile():
            local = u.toLocalFile()
            if local and local not in seen:
                seen.add(local)
                out.append(pathlib.Path(local))

    if mime.hasUrls():
        for u in mime.urls():
            _add_url(u)
    if not out and mime.hasFormat("text/uri-list"):
        raw = bytes(mime.data("text/uri-list")).decode("utf-8", errors="ignore")
        for line in raw.splitlines():
            s = line.strip()
            if not s or s.startswith("#"):
                continue
            _add_url(QtCore.QUrl.fromEncoded(s.encode("utf-8")))
    if not out and mime.hasText():
        for line in mime.text().splitlines():
            s = line.strip()
            if not s:
                continue
            if s.startswith("file://"):
                _add_url(QtCore.QUrl.fromEncoded(s.encode("utf-8")))
            else:
                p = pathlib.Path(s)
                if p.is_file() and str(p) not in seen:
                    seen.add(str(p))
                    out.append(p)
    return out


def _extract_qimage_from_mime(mime: QtCore.QMimeData | None) -> QtGui.QImage | None:
    """Extracts an in-memory QImage from drag/clipboard MIME data (e.g. browser or image viewer drops)."""
    if mime is None:
        return None
    if mime.hasImage():
        data = mime.imageData()
        if isinstance(data, QtGui.QImage) and not data.isNull():
            return data
        if isinstance(data, QtGui.QPixmap) and not data.isNull():
            return data.toImage()
    for fmt in mime.formats():
        low = fmt.lower()
        if low.startswith("image/"):
            raw = bytes(mime.data(fmt))
            if raw:
                img = QtGui.QImage.fromData(raw)
                if not img.isNull():
                    return img
    return None


def _mime_has_cover_payload(mime: QtCore.QMimeData | None) -> bool:
    if mime is None:
        return False
    if mime.hasUrls() or mime.hasImage() or mime.hasFormat("text/uri-list"):
        return True
    for fmt in mime.formats():
        if fmt.lower().startswith("image/"):
            return True
    if mime.hasText():
        txt = mime.text().strip()
        if txt.startswith("file://"):
            return True
        if txt and len(txt) < 1024 and "\n" not in txt and pathlib.Path(txt).is_file():
            return True
    return False


class InspectWorker(QtCore.QThread):
    inspected = Signal(str, dict, str, str)  # path_str, info_dict, icon_path_str, error_str

    def __init__(self, exe: pathlib.Path, paths: list[pathlib.Path], keys: str, icon_dir: pathlib.Path):
        super().__init__()
        self.exe = exe
        self.paths = paths
        self.keys = keys
        self.icon_dir = icon_dir

    def run(self) -> None:
        for idx, p in enumerate(self.paths):
            icon_out = self.icon_dir / f"icon_{abs(hash(str(p)))}_{idx}.jpg"
            cmd = [str(self.exe), "inspect", str(p), "--icon-out", str(icon_out), "--icons-dir", str(self.icon_dir)]
            if self.keys:
                cmd.extend(["--keys", self.keys])
            try:
                proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
                line = (proc.stdout or "").strip().splitlines()
                data = json.loads(line[-1]) if line else {"type": "error", "message": proc.stderr.strip() or "Inspect failed"}
                if data.get("type") == "inspect":
                    ip = str(icon_out) if icon_out.is_file() else ""
                    self.inspected.emit(str(p), data, ip, "")
                else:
                    self.inspected.emit(str(p), {}, "", str(data.get("message", "Inspect error")))
            except Exception as exc:
                self.inspected.emit(str(p), {}, "", str(exc))


class SdDetectWorker(QtCore.QThread):
    found = Signal(list)  # list of target strings (MTP URIs first, then local mounted drives)

    def run(self) -> None:
        out: list[str] = []
        seen: set[str] = set()
        for mtp in mtp_backend.detect_mtp_targets():
            if mtp.uri not in seen:
                seen.add(mtp.uri)
                out.append(mtp.uri)
        for p in detect_sd_candidates():
            s = str(p)
            if s not in seen:
                seen.add(s)
                out.append(s)
        self.found.emit(out)


class InstallWorker(QtCore.QThread):
    item_progress = Signal(int, str, float, float)  # row_idx, stage, percent, mbps
    item_done = Signal(int, bool, str, dict)  # row_idx, ok, detail, payload
    all_finished = Signal(int, int)  # ok_count, fail_count

    def __init__(
        self,
        exe: pathlib.Path,
        jobs: list[tuple[int, QueueItem]],
        sd_target: str,
        fs_mode: str,
        repack_mode: str,
        keys: str,
        mtp_games_dir: str = "/switch/flufinx2/input",
    ):
        super().__init__()
        self.exe = exe
        self.jobs = jobs
        self.sd_target = sd_target
        self.fs_mode = fs_mode
        self.repack_mode = repack_mode
        self.keys = keys
        self.mtp_games_dir = mtp_games_dir or "/switch/flufinx2/input"
        self._cancel = False
        self._proc: subprocess.Popen[str] | None = None
        self._mtp_proc: list[subprocess.Popen[bytes] | None] = [None]

    def request_cancel(self) -> None:
        self._cancel = True
        proc = self._proc
        if proc and proc.poll() is None:
            try:
                if os.name == "nt":
                    proc.terminate()
                else:
                    proc.send_signal(signal.SIGINT)
            except Exception:
                pass
        mproc = self._mtp_proc[0]
        if mproc and mproc.poll() is None:
            try:
                mproc.terminate()
            except Exception:
                pass

    def _run_nx2_prep(
        self,
        row_idx: int,
        item: QueueItem,
        sd_dir: pathlib.Path,
        effective_fs: str,
        games_dir_override: str,
        pct_scale: float,
    ) -> tuple[bool, str, dict[str, Any]]:
        cmd = [
            str(self.exe),
            "install",
            str(item.path),
            "--sd",
            str(sd_dir),
            "--mode",
            item.mode_override,
            "--fs",
            effective_fs,
            "--repack-lz4b",
            self.repack_mode,
        ]
        if games_dir_override:
            cmd.extend(["--games-dir", games_dir_override])
        if self.keys:
            cmd.extend(["--keys", self.keys])
        if item.program_nca:
            cmd.extend(["--program", item.program_nca])
        if item.custom_title:
            cmd.extend(["--title", item.custom_title])
        if item.custom_icon_path and item.custom_icon_path.is_file():
            cmd.extend(["--icon", str(item.custom_icon_path)])
        if item.update_path:
            cmd.extend(["--update", str(item.update_path)])
        for dlc in item.dlc_paths:
            cmd.extend(["--dlc", str(dlc)])

        self._proc = subprocess.Popen(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
            bufsize=1,
        )
        done_payload: dict[str, Any] = {}
        err_msg = ""
        assert self._proc.stdout is not None
        for raw in self._proc.stdout:
            raw = raw.strip()
            if not raw:
                continue
            try:
                ev = json.loads(raw)
            except json.JSONDecodeError:
                continue
            etype = ev.get("type")
            if etype == "progress":
                self.item_progress.emit(
                    row_idx,
                    str(ev.get("stage", "")),
                    float(ev.get("percent", 0.0)) * pct_scale,
                    float(ev.get("mbps", 0.0)),
                )
            elif etype == "done":
                done_payload = ev
            elif etype == "error":
                err_msg = str(ev.get("message", "Error"))
        rc = self._proc.wait()
        self._proc = None
        if self._cancel:
            return False, "canceled", {}
        if rc == 0 and done_payload:
            return True, "", done_payload
        return False, err_msg or f"Exit code {rc}", {}

    def run(self) -> None:
        ok_count = 0
        fail_count = 0
        is_mtp = mtp_backend.is_mtp_uri(self.sd_target)

        for row_idx, item in self.jobs:
            if self._cancel:
                self.item_done.emit(row_idx, False, "canceled", {})
                continue
            try:
                if not is_mtp:
                    ok, err, payload = self._run_nx2_prep(
                        row_idx, item, pathlib.Path(self.sd_target), self.fs_mode, "", 1.0
                    )
                    if ok:
                        ok_count += 1
                        self.item_done.emit(row_idx, True, "", payload)
                    else:
                        if err != "canceled":
                            fail_count += 1
                        self.item_done.emit(row_idx, False, err, {})
                    continue

                # --- MTP transfer path ---
                eff_mode = item.effective_mode()
                fmt = str(item.info.get("format", "")).lower()
                eff_fs = "fat32" if self.fs_mode == "auto" else self.fs_mode
                zcnt = int(item.info.get("zstd_large_count", 0))
                needs_repack = (
                    eff_mode == "direct"
                    and fmt == "nup"
                    and self.repack_mode != "never"
                    and (self.repack_mode == "always" or zcnt > 0)
                )
                fsize = int(item.info.get("total_bytes", 0))
                needs_split = eff_fs == "fat32" and fsize >= 0xFFFF0000

                # Fast zero-staging shortcut #1: single Direct Load .nup with no repack and no FAT32 split
                if (
                    eff_mode == "direct"
                    and fmt == "nup"
                    and item.path.is_file()
                    and int(item.info.get("split_parts", 1)) == 1
                    and not needs_repack
                    and not needs_split
                    and self.sd_target.startswith("mtp:/")
                ):
                    games_rel = self.mtp_games_dir.strip("/")
                    dest_rel = f"{games_rel}/{item.path.name}"

                    def direct_cb(stage: str, done: int, total: int, mbps: float, r: int = row_idx) -> None:
                        pct = (done * 100.0 / total) if total > 0 else 0.0
                        self.item_progress.emit(r, stage, pct, mbps)

                    uploaded = mtp_backend.upload_single_file_to_mtp(
                        item.path,
                        self.sd_target,
                        dest_rel,
                        direct_cb,
                        lambda: self._cancel,
                        self._mtp_proc,
                    )
                    # Merge sw2_mode=direct into remote switch/flufinx2/<tid>/game.cfg for Switch 2 .nup (preserving existing keys)
                    sw2_tid = str(item.info.get("title_id") or "").lower()
                    if sw2_tid.startswith("04"):
                        cfg_rel = f"switch/flufinx2/{sw2_tid}/game.cfg"
                        existing_raw = mtp_backend.read_mtp_file(self.sd_target, cfg_rel)
                        cfg_kv = sd_manager._parse_kv_text(existing_raw)
                        cfg_kv["sw2_mode"] = "direct"
                        cfg_kv.pop("force_lfs", None)
                        cfg_bytes = "".join(f"{k}={v}\n" for k, v in cfg_kv.items()).encode("utf-8")
                        with tempfile.NamedTemporaryFile(prefix="flufinx2_gcfg_", delete=False) as tf:
                            tf.write(cfg_bytes)
                            tmp_cfg = pathlib.Path(tf.name)
                        try:
                            mtp_backend.upload_single_file_to_mtp(
                                tmp_cfg,
                                self.sd_target,
                                cfg_rel,
                                lambda *_a: None,
                                lambda: self._cancel,
                                self._mtp_proc,
                            )
                        finally:
                            tmp_cfg.unlink(missing_ok=True)

                    eff_icon = item.effective_icon_path()
                    if eff_icon and eff_icon.is_file() and sw2_tid:
                        try:
                            mtp_backend.upload_single_file_to_mtp(
                                eff_icon,
                                self.sd_target,
                                f"switch/flufinx2/cache/{sw2_tid}.jpg",
                                lambda *_a: None,
                                lambda: self._cancel,
                                self._mtp_proc,
                            )
                        except Exception:
                            pass
                    ok_count += 1
                    self.item_done.emit(
                        row_idx,
                        True,
                        "",
                        {
                            "mode": "direct",
                            "output_path": f"{self.sd_target.rstrip('/')}/{dest_rel}",
                            "output_bytes": uploaded,
                            "repacked_files": 0,
                        },
                    )
                    continue

                # Fast zero-staging shortcut #2: Switch 1 Direct (.nsp/.xci) when all packages are single files <4 GiB and none are .nsz
                sw1_direct_pkgs: list[tuple[pathlib.Path, str]] = []
                sw1_can_zero_stage = False
                if (
                    eff_mode == "direct"
                    and fmt in ("nsp", "xci")
                    and self.sd_target.startswith("mtp:/")
                    and item.path.is_file()
                    and int(item.info.get("split_parts", 1)) == 1
                ):
                    sw1_direct_pkgs.append((item.path, ""))
                    if item.update_path:
                        sw1_direct_pkgs.append((item.update_path, "_update"))
                    for di, dp in enumerate(item.dlc_paths, 1):
                        sw1_direct_pkgs.append((dp, f"_dlc{di}"))
                    sw1_can_zero_stage = True
                    for p, _suf in sw1_direct_pkgs:
                        low_p = p.name.lower()
                        if not p.is_file() or low_p.endswith(".nsz"):
                            sw1_can_zero_stage = False
                            break
                        if eff_fs == "fat32" and p.stat().st_size >= 0xFFFF0000:
                            sw1_can_zero_stage = False
                            break

                if sw1_can_zero_stage:
                    tid = str(item.info.get("base_title_id") or item.info.get("title_id") or "").lower()
                    raw_folder = re.sub(r'[<>:"/\\|?*\x00-\x1f]+', " ", item.effective_title())
                    raw_folder = " ".join(raw_folder.split()).strip(" .")[:80].rstrip(" .")
                    folder_name = raw_folder or tid or item.path.stem
                    games_rel = self.mtp_games_dir.strip("/")
                    folder_rel = f"{games_rel}/{folder_name}"
                    total_all = sum(p.stat().st_size for p, _ in sw1_direct_pkgs) or 1
                    uploaded_so_far = 0
                    used_names: set[str] = set()
                    primary_rel = ""

                    for p, suf in sw1_direct_pkgs:
                        if self._cancel:
                            raise RuntimeError("canceled")
                        fname = p.name
                        if fname.lower() in used_names:
                            fname = f"{p.stem}{suf}{p.suffix}"
                        used_names.add(fname.lower())
                        dst_rel = f"{folder_rel}/{fname}"
                        if not primary_rel:
                            primary_rel = dst_rel
                        base_off = uploaded_so_far

                        def sw1_cb(stage: str, done: int, _total: int, mbps: float, r: int = row_idx, off: int = base_off) -> None:
                            pct = min(100.0, ((off + done) * 100.0) / total_all)
                            self.item_progress.emit(r, stage, pct, mbps)

                        uploaded_so_far += mtp_backend.upload_single_file_to_mtp(
                            p,
                            self.sd_target,
                            dst_rel,
                            sw1_cb,
                            lambda: self._cancel,
                            self._mtp_proc,
                        )

                    # Merge sw1_mode=direct into remote switch/flufinx2/<tid>/game.cfg (preserving existing keys)
                    if tid:
                        cfg_rel = f"switch/flufinx2/{tid}/game.cfg"
                        existing_raw = mtp_backend.read_mtp_file(self.sd_target, cfg_rel)
                        cfg_kv = sd_manager._parse_kv_text(existing_raw)
                        cfg_kv["sw1_mode"] = "direct"
                        cfg_bytes = "".join(f"{k}={v}\n" for k, v in cfg_kv.items()).encode("utf-8")
                        with tempfile.NamedTemporaryFile(prefix="flufinx2_gcfg_", delete=False) as tf:
                            tf.write(cfg_bytes)
                            tmp_cfg = pathlib.Path(tf.name)
                        try:
                            mtp_backend.upload_single_file_to_mtp(
                                tmp_cfg,
                                self.sd_target,
                                cfg_rel,
                                lambda *_a: None,
                                lambda: self._cancel,
                                self._mtp_proc,
                            )
                        finally:
                            tmp_cfg.unlink(missing_ok=True)

                    eff_icon = item.effective_icon_path()
                    if eff_icon and eff_icon.is_file() and tid:
                        try:
                            mtp_backend.upload_single_file_to_mtp(
                                eff_icon,
                                self.sd_target,
                                f"switch/flufinx2/cache/{tid}.jpg",
                                lambda *_a: None,
                                lambda: self._cancel,
                                self._mtp_proc,
                            )
                        except Exception:
                            pass

                    ok_count += 1
                    self.item_done.emit(
                        row_idx,
                        True,
                        "",
                        {
                            "mode": "direct",
                            "sw1_direct": True,
                            "output_path": f"{self.sd_target.rstrip('/')}/{primary_rel}",
                            "output_bytes": uploaded_so_far,
                            "repacked_files": 0,
                            "dlcs_installed": len(item.dlc_paths),
                        },
                    )
                    continue

                # 2-phase MTP pipeline: stage on disk-backed storage (never /tmp tmpfs!), then stream over MTP
                est_stage = fsize * (2 if fmt == "nsz" else 1)
                if item.update_path and item.update_path.exists():
                    us = item.update_path.stat().st_size if item.update_path.is_file() else 0
                    est_stage += us * (2 if item.update_path.name.lower().endswith(".nsz") else 1)
                for dp in item.dlc_paths:
                    if dp.exists() and dp.is_file():
                        est_stage += dp.stat().st_size * (2 if dp.name.lower().endswith(".nsz") else 1)
                staging_base = mtp_backend.choose_staging_root(item.path, est_stage)
                stage_sd = staging_base / f"job_{uuid.uuid4().hex[:10]}"
                stage_sd.mkdir(parents=True, exist_ok=True)
                try:
                    # Preserve any existing remote game.cfg keys (e.g. memory, mods_enabled, mode=docked) when nx2-prep updates game.cfg
                    if eff_mode == "direct" and fmt == "nup":
                        tid_stage = str(item.info.get("title_id") or "").lower()
                        preserve_cfg = tid_stage.startswith("04")
                    elif eff_mode == "direct":
                        tid_stage = str(item.info.get("base_title_id") or item.info.get("title_id") or "").lower()
                        preserve_cfg = bool(tid_stage)
                    else:
                        tid_stage = str(item.info.get("base_title_id") or item.info.get("title_id") or "").lower()
                        if item.selected_program_nca:
                            for pe in item.info.get("sw1_programs") or []:
                                if pe.get("nca_name") == item.selected_program_nca and pe.get("title_id"):
                                    tid_stage = str(pe["title_id"]).lower()
                                    break
                        preserve_cfg = tid_stage.startswith("04")
                    if preserve_cfg and tid_stage:
                        remote_cfg = mtp_backend.read_mtp_file(self.sd_target, f"switch/flufinx2/{tid_stage}/game.cfg")
                        if remote_cfg:
                            local_cfg = stage_sd / "switch" / "flufinx2" / tid_stage / "game.cfg"
                            local_cfg.parent.mkdir(parents=True, exist_ok=True)
                            local_cfg.write_bytes(remote_cfg)

                    ok, err, payload = self._run_nx2_prep(
                        row_idx, item, stage_sd, eff_fs, self.mtp_games_dir, 0.5
                    )
                    if not ok:
                        if err != "canceled":
                            fail_count += 1
                        self.item_done.emit(row_idx, False, err, {})
                        continue

                    def mtp_cb(stage: str, done: int, total: int, mbps: float, r: int = row_idx) -> None:
                        pct = 50.0 + ((done * 50.0 / total) if total > 0 else 0.0)
                        self.item_progress.emit(r, stage, pct, mbps)

                    uploaded = mtp_backend.upload_tree_to_mtp(
                        stage_sd,
                        self.sd_target,
                        mtp_cb,
                        lambda: self._cancel,
                        self._mtp_proc,
                    )
                    payload["output_path"] = self.sd_target
                    payload["output_bytes"] = uploaded
                    ok_count += 1
                    self.item_done.emit(row_idx, True, "", payload)
                finally:
                    shutil.rmtree(stage_sd, ignore_errors=True)
            except Exception as exc:
                self._proc = None
                msg = str(exc)
                if msg == "canceled" or self._cancel:
                    self.item_done.emit(row_idx, False, "canceled", {})
                else:
                    fail_count += 1
                    self.item_done.emit(row_idx, False, msg, {})
        self.all_finished.emit(ok_count, fail_count)


class InstalledScanWorker(QtCore.QThread):
    status = Signal(str)
    finished_scan = Signal(object, str)  # ScanSummary | None, error_str

    def __init__(self, target: str, exe: pathlib.Path, cache_dir: pathlib.Path):
        super().__init__()
        self.target = target
        self.exe = exe
        self.cache_dir = cache_dir

    def run(self) -> None:
        try:
            res = sd_manager.scan_installed_games(
                self.target, self.exe, self.cache_dir, progress_cb=lambda s: self.status.emit(s)
            )
            self.finished_scan.emit(res, "")
        except Exception as exc:
            self.finished_scan.emit(None, str(exc))


class UninstallWorker(QtCore.QThread):
    progress = Signal(str, int, int)
    finished_uninstall = Signal(bool, str, object)  # ok, error_str, InstalledGame

    def __init__(self, target: str, game: sd_manager.InstalledGame):
        super().__init__()
        self.target = target
        self.game = game

    def run(self) -> None:
        try:
            sd_manager.uninstall_game(
                self.target, self.game, progress_cb=lambda p, d, t: self.progress.emit(p, d, t)
            )
            self.finished_uninstall.emit(True, "", self.game)
        except Exception as exc:
            self.finished_uninstall.emit(False, str(exc), self.game)


class MetadataUpdateWorker(QtCore.QThread):
    finished_update = Signal(bool, str, object)  # ok, error_str, InstalledGame

    def __init__(
        self,
        target: str,
        game: sd_manager.InstalledGame,
        cache_dir: pathlib.Path,
        new_title: str | None,
        new_icon_bytes: bytes | None,
    ):
        super().__init__()
        self.target = target
        self.game = game
        self.cache_dir = cache_dir
        self.new_title = new_title
        self.new_icon_bytes = new_icon_bytes

    def run(self) -> None:
        try:
            updated = sd_manager.update_installed_game_metadata(
                self.target,
                self.game,
                self.cache_dir,
                new_title=self.new_title,
                new_icon_bytes=self.new_icon_bytes,
            )
            self.finished_update.emit(True, "", updated)
        except Exception as exc:
            self.finished_update.emit(False, str(exc), self.game)


class CoverDropLabel(QtWidgets.QLabel):
    """Dedicated cover preview drop target with drag-hover feedback (Wayland/X11/Windows/macOS)."""

    mime_dropped = Signal(object)  # QMimeData

    def __init__(self, parent: QtWidgets.QWidget | None = None):
        super().__init__(parent)
        self.setAcceptDrops(True)
        self.setFixedSize(128, 128)
        self.setAlignment(QtCore.Qt.AlignmentFlag.AlignCenter)
        self._set_dragging(False)

    def _set_dragging(self, active: bool) -> None:
        if active:
            self.setStyleSheet(
                "background-color:#1D3847; border:2px dashed #2EE6B8; border-radius:10px; "
                "color:#2EE6B8; font-weight:800; font-size:32px;"
            )
        else:
            self.setStyleSheet(
                "background-color:#223244; border:1px solid #354B63; border-radius:10px; "
                "color:#2EE6B8; font-weight:800; font-size:32px;"
            )

    def dragEnterEvent(self, event: QtGui.QDragEnterEvent) -> None:
        if _mime_has_cover_payload(event.mimeData()):
            event.acceptProposedAction()
            self._set_dragging(True)
        else:
            event.ignore()

    def dragMoveEvent(self, event: QtGui.QDragMoveEvent) -> None:
        if _mime_has_cover_payload(event.mimeData()):
            event.acceptProposedAction()
        else:
            event.ignore()

    def dragLeaveEvent(self, event: QtGui.QDragLeaveEvent) -> None:
        self._set_dragging(False)
        super().dragLeaveEvent(event)

    def dropEvent(self, event: QtGui.QDropEvent) -> None:
        self._set_dragging(False)
        if _mime_has_cover_payload(event.mimeData()):
            event.acceptProposedAction()
            self.mime_dropped.emit(event.mimeData())
        else:
            event.ignore()


class EditMetadataDialog(QtWidgets.QDialog):
    """Dialog to edit a game's display title and 256x256 JPEG cover art."""

    def __init__(
        self,
        parent: QtWidgets.QWidget,
        tr_fn: Callable[..., str],
        current_title: str,
        original_title: str,
        current_icon: pathlib.Path | None,
        original_icon: pathlib.Path | None,
        allow_title_edit: bool,
        icon_dir: pathlib.Path,
    ):
        super().__init__(parent)
        self.tr_s = tr_fn
        self.original_title = original_title
        self.original_icon = original_icon
        self.selected_icon: pathlib.Path | None = current_icon
        self.icon_changed = False
        self.allow_title_edit = allow_title_edit
        self.icon_dir = icon_dir

        self.setWindowTitle(self.tr_s("edit_dialog_title"))
        self.setAcceptDrops(True)
        self.setMinimumWidth(460)
        self.setStyleSheet(
            "QDialog { background-color:#131C26; color:#E8F0F7; }"
            "QLabel { color:#E8F0F7; }"
            "QLineEdit { background-color:#1B2735; color:#FFFFFF; border:1px solid #2F4359; border-radius:6px; padding:6px 10px; font-size:13px; }"
            "QLineEdit:disabled { color:#8FA3B8; background-color:#16202B; }"
            "QPushButton { background-color:#223244; color:#E8F0F7; border:1px solid #354B63; border-radius:6px; padding:6px 12px; font-weight:600; }"
            "QPushButton:hover { background-color:#2B3F56; }"
            "QPushButton#primaryBtn { background-color:#2EE6B8; color:#0E161E; border:none; }"
            "QPushButton#primaryBtn:hover { background-color:#4BF0C7; }"
        )

        root = QtWidgets.QVBoxLayout(self)
        root.setSpacing(12)
        root.setContentsMargins(16, 16, 16, 16)

        # Title section
        root.addWidget(QtWidgets.QLabel(self.tr_s("edit_title_label")))
        self.title_edit = QtWidgets.QLineEdit(current_title)
        self.title_edit.setEnabled(allow_title_edit)
        # Prevent QLineEdit from swallowing image file drops meant for the cover.
        self.title_edit.setAcceptDrops(False)
        root.addWidget(self.title_edit)
        if not allow_title_edit:
            note = QtWidgets.QLabel(self.tr_s("edit_title_direct_note"))
            note.setWordWrap(True)
            note.setStyleSheet("color:#8FA3B8; font-size:11px;")
            root.addWidget(note)

        # Cover art section
        root.addWidget(QtWidgets.QLabel(self.tr_s("edit_cover_label")))
        cov_row = QtWidgets.QHBoxLayout()
        cov_row.setSpacing(14)

        self.preview_lbl = CoverDropLabel()
        self.preview_lbl.mime_dropped.connect(self._apply_mime_data)
        cov_row.addWidget(self.preview_lbl)

        cov_btns = QtWidgets.QVBoxLayout()
        cov_btns.setSpacing(8)
        choose_btn = QtWidgets.QPushButton(self.tr_s("edit_choose_cover"))
        choose_btn.clicked.connect(self._choose_cover)
        cov_btns.addWidget(choose_btn)

        self.reset_btn = QtWidgets.QPushButton(self.tr_s("edit_reset_cover"))
        self.reset_btn.clicked.connect(self._reset_cover)
        cov_btns.addWidget(self.reset_btn)

        hint = QtWidgets.QLabel(self.tr_s("edit_drop_hint"))
        hint.setWordWrap(True)
        hint.setStyleSheet("color:#8FA3B8; font-size:11px;")
        cov_btns.addWidget(hint)
        cov_btns.addStretch(1)
        cov_row.addLayout(cov_btns, 1)
        root.addLayout(cov_row)

        # Dialog action buttons
        btn_row = QtWidgets.QHBoxLayout()
        btn_row.addStretch(1)
        cancel_btn = QtWidgets.QPushButton(self.tr_s("edit_cancel"))
        cancel_btn.clicked.connect(self.reject)
        btn_row.addWidget(cancel_btn)
        save_btn = QtWidgets.QPushButton(self.tr_s("edit_save"))
        save_btn.setObjectName("primaryBtn")
        save_btn.setDefault(True)
        save_btn.clicked.connect(self._on_save)
        btn_row.addWidget(save_btn)
        root.addLayout(btn_row)

        self._refresh_preview()

    def _refresh_preview(self) -> None:
        if self.selected_icon and self.selected_icon.is_file():
            pix = QtGui.QPixmap(str(self.selected_icon)).scaled(
                128, 128, QtCore.Qt.AspectRatioMode.KeepAspectRatioByExpanding, QtCore.Qt.TransformationMode.SmoothTransformation
            )
            self.preview_lbl.setPixmap(pix)
        else:
            self.preview_lbl.setPixmap(QtGui.QPixmap())
            self.preview_lbl.setText("N")
        self.reset_btn.setEnabled(bool(self.original_icon and self.original_icon.is_file() and self.selected_icon != self.original_icon))

    def _apply_image_file(self, src: pathlib.Path) -> None:
        dst = self.icon_dir / f"custom_cover_{uuid.uuid4().hex[:10]}.jpg"
        if not prepare_cover_jpeg(src, dst, 256):
            QtWidgets.QMessageBox.warning(self, self.tr_s("edit_dialog_title"), self.tr_s("edit_cover_invalid"))
            return
        self.selected_icon = dst
        self.icon_changed = True
        self._refresh_preview()

    def _apply_qimage(self, img: QtGui.QImage) -> None:
        dst = self.icon_dir / f"custom_cover_{uuid.uuid4().hex[:10]}.jpg"
        if not prepare_cover_jpeg_from_image(img, dst, 256):
            QtWidgets.QMessageBox.warning(self, self.tr_s("edit_dialog_title"), self.tr_s("edit_cover_invalid"))
            return
        self.selected_icon = dst
        self.icon_changed = True
        self._refresh_preview()

    def _apply_mime_data(self, mime: QtCore.QMimeData | None) -> bool:
        for p in _extract_local_paths_from_mime(mime):
            if p.is_file():
                self._apply_image_file(p)
                return True
        img = _extract_qimage_from_mime(mime)
        if img is not None:
            self._apply_qimage(img)
            return True
        return False

    def _choose_cover(self) -> None:
        path, _ = QtWidgets.QFileDialog.getOpenFileName(
            self,
            self.tr_s("edit_choose_cover"),
            "",
            self.tr_s("edit_cover_filter"),
        )
        if path:
            self._apply_image_file(pathlib.Path(path))

    def _reset_cover(self) -> None:
        self.selected_icon = self.original_icon
        self.icon_changed = True
        self._refresh_preview()

    def _on_save(self) -> None:
        if self.allow_title_edit and not self.title_edit.text().strip():
            return
        self.accept()

    def keyPressEvent(self, event: QtGui.QKeyEvent) -> None:
        if event.matches(QtGui.QKeySequence.StandardKey.Paste):
            cb = QtWidgets.QApplication.clipboard()
            mime = cb.mimeData() if cb is not None else None
            if mime is not None and (mime.hasImage() or _extract_local_paths_from_mime(mime)):
                if self._apply_mime_data(mime):
                    event.accept()
                    return
        super().keyPressEvent(event)

    def dragEnterEvent(self, event: QtGui.QDragEnterEvent) -> None:
        if _mime_has_cover_payload(event.mimeData()):
            event.acceptProposedAction()
            self.preview_lbl._set_dragging(True)
        else:
            event.ignore()

    def dragMoveEvent(self, event: QtGui.QDragMoveEvent) -> None:
        if _mime_has_cover_payload(event.mimeData()):
            event.acceptProposedAction()
        else:
            event.ignore()

    def dragLeaveEvent(self, event: QtGui.QDragLeaveEvent) -> None:
        self.preview_lbl._set_dragging(False)
        super().dragLeaveEvent(event)

    def dropEvent(self, event: QtGui.QDropEvent) -> None:
        self.preview_lbl._set_dragging(False)
        if _mime_has_cover_payload(event.mimeData()):
            event.acceptProposedAction()
            self._apply_mime_data(event.mimeData())
        else:
            event.ignore()

    def result_title(self) -> str:
        return " ".join(self.title_edit.text().split()).strip()


class DropZone(QtWidgets.QFrame):
    paths_dropped = Signal(list)

    def __init__(self, parent: QtWidgets.QWidget | None = None):
        super().__init__(parent)
        self.setAcceptDrops(True)
        self.setObjectName("dropZone")
        self.setMinimumHeight(104)
        lay = QtWidgets.QVBoxLayout(self)
        lay.setAlignment(QtCore.Qt.AlignmentFlag.AlignCenter)
        lay.setSpacing(6)
        self.title_lbl = QtWidgets.QLabel()
        self.title_lbl.setObjectName("dropTitle")
        self.title_lbl.setAlignment(QtCore.Qt.AlignmentFlag.AlignCenter)
        self.sub_lbl = QtWidgets.QLabel()
        self.sub_lbl.setObjectName("dropSub")
        self.sub_lbl.setAlignment(QtCore.Qt.AlignmentFlag.AlignCenter)
        lay.addWidget(self.title_lbl)
        lay.addWidget(self.sub_lbl)

    def set_texts(self, title: str, sub: str) -> None:
        self.title_lbl.setText(title)
        self.sub_lbl.setText(sub)

    def dragEnterEvent(self, event: QtGui.QDragEnterEvent) -> None:
        if event.mimeData().hasUrls() or event.mimeData().hasFormat("text/uri-list"):
            event.acceptProposedAction()
            self.setProperty("dragging", True)
            self.style().unpolish(self)
            self.style().polish(self)

    def dragMoveEvent(self, event: QtGui.QDragMoveEvent) -> None:
        if event.mimeData().hasUrls() or event.mimeData().hasFormat("text/uri-list"):
            event.acceptProposedAction()

    def dragLeaveEvent(self, event: QtGui.QDragLeaveEvent) -> None:
        self.setProperty("dragging", False)
        self.style().unpolish(self)
        self.style().polish(self)

    def dropEvent(self, event: QtGui.QDropEvent) -> None:
        self.setProperty("dragging", False)
        self.style().unpolish(self)
        self.style().polish(self)
        paths = _extract_local_paths_from_mime(event.mimeData())
        if paths:
            event.acceptProposedAction()
            self.paths_dropped.emit(paths)


class MainWindow(QtWidgets.QMainWindow):
    def __init__(self, exe: pathlib.Path, settings_path: pathlib.Path | None = None):
        super().__init__()
        self.exe = exe
        self.settings_path = settings_path or default_settings_path()
        self._loading_settings = True
        self.lang = default_lang()
        self.items: list[QueueItem] = []
        self.temp_dir = tempfile.TemporaryDirectory(prefix="nx2prep_gui_")
        self.icon_dir = pathlib.Path(self.temp_dir.name)
        self.inspect_worker: InspectWorker | None = None
        self.install_worker: InstallWorker | None = None
        self.sd_detect_worker: SdDetectWorker | None = None
        self.scan_worker: InstalledScanWorker | None = None
        self.uninstall_worker: UninstallWorker | None = None
        self.meta_worker: MetadataUpdateWorker | None = None
        self._active_edit_dialog: EditMetadataDialog | None = None
        self.installed_summary: sd_manager.ScanSummary | None = None
        self.installed_scanned_target: str = ""
        self.fs_info: dict[str, Any] = {}

        self.setAcceptDrops(True)
        self.resize(980, 700)
        self.setMinimumSize(820, 560)
        self._build_ui()
        self._apply_style()
        self._load_settings()
        self._loading_settings = False
        self._refresh_texts()
        self._detect_sd_drives()

    def _is_temp_path(self, path_str: str) -> bool:
        if not path_str:
            return False
        try:
            pathlib.Path(path_str).resolve().relative_to(self.icon_dir.resolve())
            return True
        except Exception:
            return False

    def _load_settings(self) -> None:
        cfg = load_gui_settings(self.settings_path)
        lang = str(cfg.get("language", ""))
        if lang in STRINGS:
            self.lang = lang
            li = self.lang_combo.findData(lang)
            if li >= 0:
                self.lang_combo.setCurrentIndex(li)
        fs_mode = str(cfg.get("fs_mode", ""))
        fi = self.fs_combo.findData(fs_mode)
        if fi >= 0:
            self.fs_combo.setCurrentIndex(fi)
        repack = str(cfg.get("repack_mode", ""))
        ri = self.lz4b_combo.findData(repack)
        if ri >= 0:
            self.lz4b_combo.setCurrentIndex(ri)
        self.auto_start_chk.setChecked(bool(cfg.get("auto_start", False)))
        saved_keys = str(cfg.get("prod_keys", "")).strip()
        if saved_keys and pathlib.Path(saved_keys).is_file():
            self.keys_edit.setText(saved_keys)
        saved_sd = str(cfg.get("last_sd", "")).strip()
        if saved_sd:
            self.sd_combo.blockSignals(True)
            self.sd_combo.addItem(saved_sd)
            self.sd_combo.setCurrentText(saved_sd)
            self.sd_combo.blockSignals(False)

    def _save_settings(self) -> None:
        if self._loading_settings:
            return
        keys_val = self.keys_edit.text().strip()
        if self._is_temp_path(keys_val):
            # Never persist ephemeral MTP-cached prod.keys from TemporaryDirectory
            prev = load_gui_settings(self.settings_path)
            keys_val = str(prev.get("prod_keys", "")).strip()
        data = {
            "language": self.lang,
            "fs_mode": str(self.fs_combo.currentData() or "auto"),
            "repack_mode": str(self.lz4b_combo.currentData() or "auto"),
            "auto_start": bool(self.auto_start_chk.isChecked()),
            "prod_keys": keys_val,
            "last_sd": self.sd_combo.currentText().strip(),
        }
        save_gui_settings(data, self.settings_path)

    def closeEvent(self, event: QtGui.QCloseEvent) -> None:
        self._save_settings()
        if self.install_worker and self.install_worker.isRunning():
            self.install_worker.request_cancel()
            self.install_worker.wait(3000)
        if self.sd_detect_worker and self.sd_detect_worker.isRunning():
            self.sd_detect_worker.wait(2000)
        if self.scan_worker and self.scan_worker.isRunning():
            self.scan_worker.wait(2000)
        if self.uninstall_worker and self.uninstall_worker.isRunning():
            self.uninstall_worker.wait(3000)
        if self._active_edit_dialog is not None:
            self._active_edit_dialog.close()
            self._active_edit_dialog = None
        if self.meta_worker and self.meta_worker.isRunning():
            self.meta_worker.wait(3000)
        self.temp_dir.cleanup()
        super().closeEvent(event)

    def dragEnterEvent(self, event: QtGui.QDragEnterEvent) -> None:
        if event.mimeData().hasUrls() or event.mimeData().hasFormat("text/uri-list"):
            event.acceptProposedAction()

    def dragMoveEvent(self, event: QtGui.QDragMoveEvent) -> None:
        if event.mimeData().hasUrls() or event.mimeData().hasFormat("text/uri-list"):
            event.acceptProposedAction()

    def dropEvent(self, event: QtGui.QDropEvent) -> None:
        paths = _extract_local_paths_from_mime(event.mimeData())
        if paths:
            event.acceptProposedAction()
            self.add_paths(paths)

    def tr_s(self, key: str, **kwargs: Any) -> str:
        tmpl = STRINGS.get(self.lang, STRINGS["en"]).get(key, key)
        return tmpl.format(**kwargs) if kwargs else tmpl

    def _build_ui(self) -> None:
        central = QtWidgets.QWidget()
        self.setCentralWidget(central)
        root = QtWidgets.QVBoxLayout(central)
        root.setContentsMargins(20, 18, 20, 16)
        root.setSpacing(12)

        # Header bar
        hdr = QtWidgets.QHBoxLayout()
        logo = QtWidgets.QLabel("N")
        logo.setObjectName("logoBadge")
        logo.setFixedSize(44, 44)
        logo.setAlignment(QtCore.Qt.AlignmentFlag.AlignCenter)
        hdr.addWidget(logo)

        title_col = QtWidgets.QVBoxLayout()
        title_col.setSpacing(2)
        self.title_lbl = QtWidgets.QLabel()
        self.title_lbl.setObjectName("appTitle")
        self.sub_lbl = QtWidgets.QLabel()
        self.sub_lbl.setObjectName("appSubtitle")
        title_col.addWidget(self.title_lbl)
        title_col.addWidget(self.sub_lbl)
        hdr.addLayout(title_col, 1)

        self.lang_combo = QtWidgets.QComboBox()
        self.lang_combo.addItem("Español", "es")
        self.lang_combo.addItem("English", "en")
        self.lang_combo.addItem("Português", "pt")
        idx = self.lang_combo.findData(self.lang)
        if idx >= 0:
            self.lang_combo.setCurrentIndex(idx)
        self.lang_combo.currentIndexChanged.connect(self._on_lang_changed)
        hdr.addWidget(self.lang_combo)
        root.addLayout(hdr)

        # Shared Target SD / MTP panel (used by both Prepare & Installed Games tabs)
        sd_panel = QtWidgets.QFrame()
        sd_panel.setObjectName("panel")
        sd_grid = QtWidgets.QGridLayout(sd_panel)
        sd_grid.setContentsMargins(14, 10, 14, 10)
        sd_grid.setHorizontalSpacing(10)
        sd_grid.setVerticalSpacing(6)

        self.sd_lbl = QtWidgets.QLabel()
        self.sd_combo = QtWidgets.QComboBox()
        self.sd_combo.setEditable(True)
        self.sd_combo.setSizePolicy(QtWidgets.QSizePolicy.Policy.Expanding, QtWidgets.QSizePolicy.Policy.Fixed)
        self.sd_combo.currentTextChanged.connect(self._on_sd_changed)
        self.sd_browse_btn = QtWidgets.QPushButton()
        self.sd_browse_btn.clicked.connect(self._browse_sd)
        self.sd_detect_btn = QtWidgets.QPushButton()
        self.sd_detect_btn.clicked.connect(lambda: self._detect_sd_drives(manual=True))

        self.fs_pill = QtWidgets.QLabel("")
        self.fs_pill.setObjectName("fsPill")
        self.sd_info_lbl = QtWidgets.QLabel("")
        self.sd_info_lbl.setObjectName("mutedText")

        sd_grid.addWidget(self.sd_lbl, 0, 0)
        sd_grid.addWidget(self.sd_combo, 0, 1, 1, 3)
        sd_grid.addWidget(self.sd_browse_btn, 0, 4)
        sd_grid.addWidget(self.sd_detect_btn, 0, 5)

        sd_status_row = QtWidgets.QHBoxLayout()
        sd_status_row.addWidget(self.fs_pill)
        sd_status_row.addWidget(self.sd_info_lbl, 1)
        sd_grid.addLayout(sd_status_row, 1, 1, 1, 5)

        self.sd_space_row = QtWidgets.QWidget()
        sp_lay = QtWidgets.QHBoxLayout(self.sd_space_row)
        sp_lay.setContentsMargins(0, 2, 0, 0)
        sp_lay.setSpacing(10)
        self.sd_space_bar = QtWidgets.QProgressBar()
        self.sd_space_bar.setRange(0, 1000)
        self.sd_space_bar.setTextVisible(False)
        self.sd_space_bar.setFixedHeight(9)
        self.sd_space_bar.setMinimumWidth(180)
        self.sd_space_lbl = QtWidgets.QLabel("")
        self.sd_space_lbl.setObjectName("mutedText")
        sp_lay.addWidget(self.sd_space_bar, 1)
        sp_lay.addWidget(self.sd_space_lbl)
        self.sd_space_row.setVisible(False)
        sd_grid.addWidget(self.sd_space_row, 2, 1, 1, 5)
        root.addWidget(sd_panel)

        # Main Tab Widget: Tab 0 = Prepare & Install, Tab 1 = Installed Games
        self.tabs = QtWidgets.QTabWidget()
        self.tabs.setObjectName("mainTabs")
        self.tabs.currentChanged.connect(self._on_tab_changed)
        root.addWidget(self.tabs, 1)

        # --- Tab 0: Prepare & Install ---
        prep_tab = QtWidgets.QWidget()
        prep_lay = QtWidgets.QVBoxLayout(prep_tab)
        prep_lay.setContentsMargins(0, 10, 0, 0)
        prep_lay.setSpacing(10)

        cfg_panel = QtWidgets.QFrame()
        cfg_panel.setObjectName("panel")
        cfg_grid = QtWidgets.QGridLayout(cfg_panel)
        cfg_grid.setContentsMargins(14, 10, 14, 10)
        cfg_grid.setHorizontalSpacing(10)
        cfg_grid.setVerticalSpacing(8)

        self.fs_lbl = QtWidgets.QLabel()
        self.fs_combo = QtWidgets.QComboBox()
        self.fs_combo.addItem("Auto", "auto")
        self.fs_combo.addItem("FAT32 (<4 GiB)", "fat32")
        self.fs_combo.addItem("exFAT", "exfat")
        self.fs_combo.currentIndexChanged.connect(self._on_fs_option_changed)

        self.lz4b_lbl = QtWidgets.QLabel()
        self.lz4b_combo = QtWidgets.QComboBox()
        self.lz4b_combo.addItem("Auto", "auto")
        self.lz4b_combo.addItem("Always", "always")
        self.lz4b_combo.addItem("Never", "never")
        self.lz4b_combo.currentIndexChanged.connect(self._save_settings)

        self.auto_start_chk = QtWidgets.QCheckBox()
        self.auto_start_chk.toggled.connect(self._save_settings)

        cfg_grid.addWidget(self.fs_lbl, 0, 0)
        cfg_grid.addWidget(self.fs_combo, 0, 1)
        cfg_grid.addWidget(self.lz4b_lbl, 0, 2)
        cfg_grid.addWidget(self.lz4b_combo, 0, 3)
        cfg_grid.addWidget(self.auto_start_chk, 0, 4, 1, 2)

        self.keys_lbl = QtWidgets.QLabel()
        self.keys_edit = QtWidgets.QLineEdit()
        self.keys_edit.textChanged.connect(self._save_settings)
        self.keys_browse_btn = QtWidgets.QPushButton()
        self.keys_browse_btn.clicked.connect(self._browse_keys)

        cfg_grid.addWidget(self.keys_lbl, 1, 0)
        cfg_grid.addWidget(self.keys_edit, 1, 1, 1, 4)
        cfg_grid.addWidget(self.keys_browse_btn, 1, 5)

        prep_lay.addWidget(cfg_panel)

        # Drag & Drop zone
        self.drop_zone = DropZone()
        self.drop_zone.paths_dropped.connect(self.add_paths)
        prep_lay.addWidget(self.drop_zone)

        # Queue list (scroll area with custom game cards)
        self.scroll = QtWidgets.QScrollArea()
        self.scroll.setWidgetResizable(True)
        self.scroll.setFrameShape(QtWidgets.QFrame.Shape.NoFrame)
        self.cards_container = QtWidgets.QWidget()
        self.cards_layout = QtWidgets.QVBoxLayout(self.cards_container)
        self.cards_layout.setContentsMargins(0, 0, 0, 0)
        self.cards_layout.setSpacing(8)
        self.cards_layout.addStretch(1)
        self.scroll.setWidget(self.cards_container)
        prep_lay.addWidget(self.scroll, 1)

        # Footer action bar
        foot = QtWidgets.QHBoxLayout()
        self.add_files_btn = QtWidgets.QPushButton()
        self.add_files_btn.clicked.connect(self._pick_files)
        self.add_folder_btn = QtWidgets.QPushButton()
        self.add_folder_btn.clicked.connect(self._pick_split_folder)
        self.clear_done_btn = QtWidgets.QPushButton()
        self.clear_done_btn.clicked.connect(self._clear_done)
        self.clear_all_btn = QtWidgets.QPushButton()
        self.clear_all_btn.clicked.connect(self._clear_all)
        self.cancel_btn = QtWidgets.QPushButton()
        self.cancel_btn.setObjectName("dangerBtn")
        self.cancel_btn.setVisible(False)
        self.cancel_btn.clicked.connect(self._cancel_install)
        self.start_btn = QtWidgets.QPushButton()
        self.start_btn.setObjectName("primaryBtn")
        self.start_btn.clicked.connect(self._start_install)

        foot.addWidget(self.add_files_btn)
        foot.addWidget(self.add_folder_btn)
        foot.addWidget(self.clear_done_btn)
        foot.addWidget(self.clear_all_btn)
        foot.addStretch(1)
        foot.addWidget(self.cancel_btn)
        foot.addWidget(self.start_btn)
        prep_lay.addLayout(foot)

        self.tabs.addTab(prep_tab, "")

        # --- Tab 1: Installed Games Manager ---
        inst_tab = QtWidgets.QWidget()
        inst_lay = QtWidgets.QVBoxLayout(inst_tab)
        inst_lay.setContentsMargins(0, 10, 0, 0)
        inst_lay.setSpacing(10)

        inst_bar = QtWidgets.QFrame()
        inst_bar.setObjectName("panel")
        ib_lay = QtWidgets.QHBoxLayout(inst_bar)
        ib_lay.setContentsMargins(14, 10, 14, 10)
        ib_lay.setSpacing(10)

        self.inst_filter_combo = QtWidgets.QComboBox()
        self.inst_filter_combo.addItem("All", "all")
        self.inst_filter_combo.addItem("Direct Load", "direct")
        self.inst_filter_combo.addItem("LayeredFS", "layeredfs")
        self.inst_filter_combo.currentIndexChanged.connect(self._rebuild_installed_cards)

        self.inst_search_edit = QtWidgets.QLineEdit()
        self.inst_search_edit.setClearButtonEnabled(True)
        self.inst_search_edit.textChanged.connect(self._rebuild_installed_cards)

        self.inst_summary_lbl = QtWidgets.QLabel("")
        self.inst_summary_lbl.setObjectName("mutedText")

        self.inst_refresh_btn = QtWidgets.QPushButton()
        self.inst_refresh_btn.setObjectName("primaryBtn")
        self.inst_refresh_btn.clicked.connect(self._scan_installed_games)

        ib_lay.addWidget(self.inst_filter_combo)
        ib_lay.addWidget(self.inst_search_edit, 1)
        ib_lay.addWidget(self.inst_summary_lbl)
        ib_lay.addWidget(self.inst_refresh_btn)
        inst_lay.addWidget(inst_bar)

        self.inst_status_lbl = QtWidgets.QLabel("")
        self.inst_status_lbl.setObjectName("mutedText")
        self.inst_status_lbl.setVisible(False)
        inst_lay.addWidget(self.inst_status_lbl)

        self.inst_pbar = QtWidgets.QProgressBar()
        self.inst_pbar.setRange(0, 0)
        self.inst_pbar.setVisible(False)
        inst_lay.addWidget(self.inst_pbar)

        self.inst_scroll = QtWidgets.QScrollArea()
        self.inst_scroll.setWidgetResizable(True)
        self.inst_scroll.setFrameShape(QtWidgets.QFrame.Shape.NoFrame)
        self.inst_container = QtWidgets.QWidget()
        self.inst_layout = QtWidgets.QVBoxLayout(self.inst_container)
        self.inst_layout.setContentsMargins(0, 0, 0, 0)
        self.inst_layout.setSpacing(8)
        self.inst_layout.addStretch(1)
        self.inst_scroll.setWidget(self.inst_container)
        inst_lay.addWidget(self.inst_scroll, 1)

        self.inst_footer_lbl = QtWidgets.QLabel("")
        self.inst_footer_lbl.setObjectName("mutedText")
        inst_lay.addWidget(self.inst_footer_lbl)

        self.tabs.addTab(inst_tab, "")

        self.card_widgets: list[dict[str, Any]] = []

    def _apply_style(self) -> None:
        self.setStyleSheet(
            """
            QMainWindow, QWidget { background-color: #0E1520; color: #E6EDF6; font-family: "Noto Sans", "Segoe UI", sans-serif; font-size: 13px; }
            QLabel, QCheckBox { background-color: transparent; }
            QCheckBox { spacing: 7px; }
            QCheckBox::indicator { width: 16px; height: 16px; border-radius: 4px; border: 1px solid #3B526B; background-color: #0E1520; }
            QCheckBox::indicator:checked { background-color: #2EE6B8; border: 1px solid #2EE6B8; }
            #logoBadge { background-color: #2EE6B8; color: #0B131D; font-weight: 800; font-size: 24px; border-radius: 12px; }
            #appTitle { font-size: 20px; font-weight: 700; color: #FFFFFF; }
            #appSubtitle { font-size: 12px; color: #8FA3B8; }
            #panel { background-color: #162130; border: 1px solid #243447; border-radius: 12px; }
            #dropZone { background-color: #131D2B; border: 2px dashed #2C435C; border-radius: 12px; }
            #dropZone[dragging="true"] { background-color: #18303B; border: 2px dashed #2EE6B8; }
            #dropTitle { font-size: 15px; font-weight: 600; color: #E6EDF6; }
            #dropSub { font-size: 12px; color: #8FA3B8; }
            #gameCard { background-color: #162130; border: 1px solid #243447; border-radius: 10px; }
            #badgeDirect { background-color: #183B35; color: #2EE6B8; border: 1px solid #2EE6B8; border-radius: 6px; padding: 2px 8px; font-weight: 700; font-size: 11px; }
            #badgeLayered { background-color: #16324A; color: #60C6FF; border: 1px solid #60C6FF; border-radius: 6px; padding: 2px 8px; font-weight: 700; font-size: 11px; }
            #badgeSave { background-color: #1E2E42; color: #9BD3FF; border: 1px solid #4877A8; border-radius: 6px; padding: 2px 7px; font-weight: 700; font-size: 10px; }
            #badgeLz4b { background-color: #1B3626; color: #79F2A8; border: 1px solid #3B9E62; border-radius: 6px; padding: 2px 7px; font-weight: 700; font-size: 10px; }
            #badgeWarn { background-color: #3D2B16; color: #FFD166; border: 1px solid #C8963E; border-radius: 6px; padding: 2px 7px; font-weight: 700; font-size: 10px; }
            QTabWidget::pane { border: none; background-color: transparent; }
            QTabBar::tab { background-color: #162130; color: #8FA3B8; border: 1px solid #243447; border-bottom: none; border-top-left-radius: 8px; border-top-right-radius: 8px; padding: 7px 18px; margin-right: 4px; font-weight: 600; }
            QTabBar::tab:selected { background-color: #1F2E42; color: #2EE6B8; border-color: #2EE6B8; }
            QTabBar::tab:hover:!selected { color: #E6EDF6; background-color: #1B293B; }
            #fsPill { background-color: #1B2B3F; color: #2EE6B8; border-radius: 6px; padding: 2px 8px; font-weight: 700; font-size: 11px; }
            #mutedText { color: #8FA3B8; font-size: 12px; }
            #savingsText { color: #FFD166; font-size: 11px; }
            QLineEdit, QComboBox { background-color: #0E1520; border: 1px solid #2B3D52; border-radius: 6px; padding: 5px 8px; color: #E6EDF6; }
            QPushButton { background-color: #1F2E42; border: 1px solid #2E4259; border-radius: 7px; padding: 7px 14px; color: #E6EDF6; font-weight: 600; }
            QPushButton:hover { background-color: #283C54; }
            QPushButton:disabled { color: #6E8297; }
            #primaryBtn { background-color: #2EE6B8; color: #0B131D; border: none; padding: 8px 20px; font-weight: 700; }
            #primaryBtn:hover { background-color: #4BF0C6; }
            #dangerBtn { background-color: #7A2B2B; color: #FFD4C4; border: 1px solid #B84A4A; padding: 8px 18px; }
            QProgressBar { background-color: #0E1520; border: 1px solid #243447; border-radius: 5px; height: 10px; text-align: center; }
            QProgressBar::chunk { background-color: #2EE6B8; border-radius: 4px; }
            """
        )

    def _refresh_texts(self) -> None:
        self.setWindowTitle(self.tr_s("app_title"))
        self.title_lbl.setText(self.tr_s("app_title"))
        self.sub_lbl.setText(self.tr_s("subtitle"))
        self.sd_lbl.setText(self.tr_s("sd_label"))
        self.sd_browse_btn.setText(self.tr_s("browse"))
        self.sd_detect_btn.setText(self.tr_s("refresh_sd"))
        self.fs_lbl.setText(self.tr_s("fs_mode"))
        self.fs_combo.setItemText(0, self.tr_s("fs_auto"))
        self.lz4b_lbl.setText(self.tr_s("lz4b_label"))
        self.lz4b_combo.setItemText(0, self.tr_s("lz4b_auto"))
        self.lz4b_combo.setItemText(1, self.tr_s("lz4b_always"))
        self.lz4b_combo.setItemText(2, self.tr_s("lz4b_never"))
        self.auto_start_chk.setText(self.tr_s("auto_start"))
        self.keys_lbl.setText(self.tr_s("keys_label"))
        self.keys_edit.setPlaceholderText(self.tr_s("keys_none"))
        self.keys_browse_btn.setText(self.tr_s("keys_pick"))
        self.drop_zone.set_texts(self.tr_s("drop_title"), self.tr_s("drop_sub"))
        self.add_files_btn.setText(self.tr_s("add_files"))
        self.add_folder_btn.setText(self.tr_s("add_folder"))
        self.clear_done_btn.setText(self.tr_s("clear_done"))
        self.clear_all_btn.setText(self.tr_s("clear_all"))
        self.start_btn.setText(self.tr_s("start_btn"))
        self.cancel_btn.setText(self.tr_s("cancel_btn"))
        self.tabs.setTabText(0, self.tr_s("tab_prepare"))
        self.tabs.setTabText(1, self.tr_s("tab_installed"))
        self.inst_filter_combo.setItemText(0, self.tr_s("inst_filter_all"))
        self.inst_filter_combo.setItemText(1, self.tr_s("mode_direct"))
        self.inst_filter_combo.setItemText(2, self.tr_s("mode_layeredfs"))
        self.inst_search_edit.setPlaceholderText(self.tr_s("inst_search_ph"))
        self.inst_refresh_btn.setText(self.tr_s("inst_refresh"))
        self.inst_footer_lbl.setText(self.tr_s("inst_saves_footer"))
        self._update_sd_status_ui()
        self._rebuild_cards()
        self._rebuild_installed_cards()

    def _on_lang_changed(self) -> None:
        self.lang = str(self.lang_combo.currentData())
        self._save_settings()
        self._refresh_texts()

    def _on_fs_option_changed(self) -> None:
        self._save_settings()
        self._update_sd_status_ui()

    def _detect_sd_drives(self, manual: bool = False) -> None:
        if self.sd_detect_worker and self.sd_detect_worker.isRunning():
            return
        self._sd_detect_manual = bool(manual)
        self.sd_detect_btn.setEnabled(False)
        self.sd_info_lbl.setText(self.tr_s("detecting_sd"))
        self.sd_detect_worker = SdDetectWorker()
        self.sd_detect_worker.found.connect(self._on_sd_detected)
        self.sd_detect_worker.start()

    def _on_sd_detected(self, targets: list[str]) -> None:
        self.sd_detect_btn.setEnabled(True)
        manual = getattr(self, "_sd_detect_manual", False)
        self._sd_detect_manual = False
        current = self.sd_combo.currentText().strip()
        self.sd_combo.blockSignals(True)
        self.sd_combo.clear()
        for t in targets:
            self.sd_combo.addItem(t)
        found_idx = self.sd_combo.findText(current) if current else -1
        best_is_switch = bool(targets) and _is_likely_switch_target(targets[0])
        current_is_switch = bool(current) and _is_likely_switch_target(current)
        prefer_best = best_is_switch and (
            not current_is_switch
            or (manual and mtp_backend.is_mtp_uri(targets[0]) and not mtp_backend.is_mtp_uri(current))
        )
        if prefer_best:
            self.sd_combo.setCurrentIndex(0)
            if current and found_idx < 0 and not mtp_backend.is_mtp_uri(current) and pathlib.Path(current).exists():
                self.sd_combo.addItem(current)
        elif found_idx >= 0:
            self.sd_combo.setCurrentIndex(found_idx)
        elif current and not mtp_backend.is_mtp_uri(current) and pathlib.Path(current).exists():
            self.sd_combo.insertItem(0, current)
            self.sd_combo.setCurrentIndex(0)
        elif self.sd_combo.count() > 0:
            self.sd_combo.setCurrentIndex(0)
            if current:
                self.sd_combo.addItem(current)
        elif current:
            self.sd_combo.addItem(current)
            self.sd_combo.setCurrentIndex(0)
        self.sd_combo.blockSignals(False)
        self._on_sd_changed(self.sd_combo.currentText())

    def _browse_sd(self) -> None:
        start = "" if mtp_backend.is_mtp_uri(self.sd_combo.currentText()) else self.sd_combo.currentText()
        chosen = QtWidgets.QFileDialog.getExistingDirectory(self, self.tr_s("sd_label"), start)
        if chosen:
            if self.sd_combo.findText(chosen) < 0:
                self.sd_combo.insertItem(0, chosen)
            self.sd_combo.setCurrentText(chosen)

    def _browse_keys(self) -> None:
        chosen, _ = QtWidgets.QFileDialog.getOpenFileName(
            self, self.tr_s("keys_label"), self.keys_edit.text(), "prod.keys (prod.keys *.keys);;All files (*)"
        )
        if chosen:
            self.keys_edit.setText(chosen)

    def _on_sd_changed(self, text: str) -> None:
        p = text.strip()
        self._save_settings()
        self.fs_info = {}
        if p != self.installed_scanned_target:
            self.installed_summary = None
            self.installed_scanned_target = ""
            if self.tabs.currentIndex() == 1 and p:
                self._scan_installed_games()
            else:
                self._rebuild_installed_cards()
        if not p:
            self._update_sd_status_ui()
            return
        if mtp_backend.is_mtp_uri(p):
            self.fs_info = mtp_backend.inspect_mtp_sd(p, self.icon_dir)
            if self.fs_info.get("prod_keys") and not self.keys_edit.text().strip():
                self.keys_edit.setText(self.fs_info["prod_keys"])
            self._update_sd_status_ui()
            return
        if not pathlib.Path(p).exists():
            self._update_sd_status_ui()
            return
        try:
            proc = subprocess.run(
                [str(self.exe), "fs-info", p], capture_output=True, text=True, encoding="utf-8", errors="replace"
            )
            lines = (proc.stdout or "").strip().splitlines()
            if lines:
                data = json.loads(lines[-1])
                if data.get("type") == "fs_info":
                    self.fs_info = data
                    if data.get("prod_keys") and not self.keys_edit.text().strip():
                        self.keys_edit.setText(data["prod_keys"])
        except Exception:
            pass
        self._update_sd_status_ui()

    def _update_sd_status_ui(self) -> None:
        if not self.fs_info:
            self.fs_pill.setVisible(False)
            self.sd_info_lbl.setText("")
            self.sd_space_row.setVisible(False)
            return
        self.fs_pill.setVisible(True)
        total = int(self.fs_info.get("total_bytes", 0))
        free = int(self.fs_info.get("free_bytes", 0))
        if total > 0:
            used = max(0, total - free)
            pct = (used * 100.0) / total
            fill = "#FF6B6B" if pct >= 90.0 else ("#FFD166" if pct >= 75.0 else "#2EE6B8")
            self.sd_space_bar.setStyleSheet(
                f"QProgressBar {{ background-color: #0E1520; border: 1px solid #243447; border-radius: 4px; }}"
                f"QProgressBar::chunk {{ background-color: {fill}; border-radius: 3px; }}"
            )
            self.sd_space_bar.setValue(int(round(pct * 10.0)))
            self.sd_space_lbl.setText(
                self.tr_s(
                    "sd_space_bar",
                    used=human_size(used),
                    free=human_size(free),
                    total=human_size(total),
                    pct=pct,
                )
            )
            self.sd_space_row.setVisible(True)
        else:
            self.sd_space_row.setVisible(False)

        if self.fs_info.get("is_mtp"):
            fs_sel = str(self.fs_combo.currentData())
            self.fs_pill.setText(self.tr_s("mtp_exfat_tag") if fs_sel == "exfat" else self.tr_s("mtp_fat32_tag"))
            self.sd_info_lbl.setText(
                self.tr_s("mtp_info", games=self.fs_info.get("games_dir", "/switch/flufinx2/input"))
            )
            return
        if self.fs_info.get("is_fat32"):
            self.fs_pill.setText(self.tr_s("fs_fat32_tag"))
        else:
            fs_name = str(self.fs_info.get("fs_type", "exfat")).upper()
            self.fs_pill.setText(self.tr_s("fs_exfat_tag", fs=fs_name))
        self.sd_info_lbl.setText(
            self.tr_s(
                "free_space",
                free=human_size(free),
                games=self.fs_info.get("games_dir", "/switch/flufinx2/input"),
            )
        )

    def _pick_files(self) -> None:
        files, _ = QtWidgets.QFileDialog.getOpenFileNames(
            self,
            self.tr_s("add_files"),
            "",
            "Switch Backups (*.nup *.nsp *.xci *.nsz *.00);;All files (*)",
        )
        if files:
            self.add_paths([pathlib.Path(f) for f in files])

    def _pick_split_folder(self) -> None:
        chosen = QtWidgets.QFileDialog.getExistingDirectory(self, self.tr_s("add_folder"))
        if chosen:
            self.add_paths([pathlib.Path(chosen)])

    def add_paths(self, raw_paths: list[pathlib.Path]) -> None:
        expanded: list[pathlib.Path] = []
        for p in raw_paths:
            if is_supported_input(p):
                expanded.append(p)
            elif p.is_dir():
                for child in sorted(p.iterdir()):
                    if is_supported_input(child):
                        expanded.append(child)
        # Deduplicate against already queued paths
        existing = {str(it.path.resolve()) for it in self.items}
        fresh = [p for p in expanded if str(p.resolve()) not in existing]
        if not fresh:
            return
        self.inspect_worker = InspectWorker(self.exe, fresh, self.keys_edit.text().strip(), self.icon_dir)
        self.inspect_worker.inspected.connect(self._on_item_inspected)
        self.inspect_worker.finished.connect(self._on_inspect_batch_finished)
        self.inspect_worker.start()

    def _on_item_inspected(self, path_str: str, info: dict[str, Any], icon_str: str, err: str) -> None:
        p = pathlib.Path(path_str)
        if err:
            item = QueueItem(path=p, info={"title": p.name, "format": "?", "recommended_mode": "direct"}, status="error", status_detail=err)
            self.items.append(item)
            self._rebuild_cards()
            return

        base_tid = str(info.get("base_title_id", "")).lower()
        # Pair Switch 1 updates and DLCs automatically onto their base game card(s) if already present
        if info.get("is_update") and info.get("format") != "nup":
            matched_any = False
            for it in self.items:
                if str(it.info.get("base_title_id", "")).lower() == base_tid and not it.info.get("is_update") and not it.info.get("is_dlc"):
                    it.update_path = p
                    it.update_version = str(info.get("version", ""))
                    matched_any = True
            if matched_any:
                self._rebuild_cards()
                return
        if info.get("is_dlc"):
            matched_any = False
            for it in self.items:
                if str(it.info.get("base_title_id", "")).lower() == base_tid and not it.info.get("is_update") and not it.info.get("is_dlc"):
                    if p not in it.dlc_paths:
                        it.dlc_paths.append(p)
                    matched_any = True
            if matched_any:
                self._rebuild_cards()
                return

        programs = info.get("programs") or []
        if len(programs) > 1 and info.get("format") != "nup":
            # Multi-program Switch 1 collection (e.g. Kingdom Hearts, 3D All-Stars):
            # expand into one independent selectable card per sub-game so each can be
            # installed and launched directly without relying on donor ExecuteProgram!
            new_cards: list[QueueItem] = []
            for pe in programs:
                sub_info = dict(info)
                sub_info["title_id"] = str(pe.get("title_id", info.get("title_id", "")))
                sub_info["title"] = str(pe.get("title") or f"{info.get('title', p.name)} [Program {pe.get('index', 0)}]")
                sub_info["publisher"] = str(pe.get("publisher") or info.get("publisher", ""))
                sub_info["version"] = str(pe.get("version") or info.get("version", ""))
                sub_info["total_bytes"] = int(pe.get("size", 0))
                picon = str(pe.get("icon_path", ""))
                ip = pathlib.Path(picon) if picon and pathlib.Path(picon).is_file() else (pathlib.Path(icon_str) if icon_str else None)
                new_cards.append(
                    QueueItem(
                        path=p,
                        info=sub_info,
                        icon_path=ip,
                        program_nca=str(pe.get("nca", "")),
                        program_index=int(pe.get("index", 0)),
                    )
                )
            # Attach any waiting updates/DLCs matching this collection's base_title_id to each card
            remaining: list[QueueItem] = []
            for other in self.items:
                ob = str(other.info.get("base_title_id", "")).lower()
                if ob == base_tid and other.info.get("is_update") and other.info.get("format") != "nup":
                    for c in new_cards:
                        if not c.update_path:
                            c.update_path = other.path
                            c.update_version = str(other.info.get("version", ""))
                elif ob == base_tid and other.info.get("is_dlc"):
                    for c in new_cards:
                        c.dlc_paths.append(other.path)
                else:
                    remaining.append(other)
            remaining.extend(new_cards)
            self.items = remaining
            self._rebuild_cards()
            return

        item = QueueItem(path=p, info=info, icon_path=pathlib.Path(icon_str) if icon_str else None)
        # Also attach any previously-dropped standalone update/DLC waiting in the list
        remaining: list[QueueItem] = []
        for other in self.items:
            ob = str(other.info.get("base_title_id", "")).lower()
            if ob == base_tid and other.info.get("is_update") and other.info.get("format") != "nup" and not item.update_path:
                item.update_path = other.path
                item.update_version = str(other.info.get("version", ""))
            elif ob == base_tid and other.info.get("is_dlc"):
                item.dlc_paths.append(other.path)
            else:
                remaining.append(other)
        remaining.append(item)
        self.items = remaining
        self._rebuild_cards()

    def _on_inspect_batch_finished(self) -> None:
        if self.auto_start_chk.isChecked() and not (self.install_worker and self.install_worker.isRunning()):
            if self.sd_combo.currentText().strip() and any(it.status == "pending" for it in self.items):
                self._start_install()

    def _rebuild_cards(self) -> None:
        while self.cards_layout.count() > 1:
            child = self.cards_layout.takeAt(0)
            w = child.widget()
            if w:
                w.setParent(None)
                w.deleteLater()
        self.card_widgets.clear()

        busy = bool(self.install_worker and self.install_worker.isRunning())
        for idx, item in enumerate(self.items):
            card = QtWidgets.QFrame()
            card.setObjectName("gameCard")
            row = QtWidgets.QHBoxLayout(card)
            row.setContentsMargins(12, 10, 12, 10)
            row.setSpacing(12)

            # Icon (clickable when pending to edit title & cover art)
            icon_btn = QtWidgets.QPushButton()
            icon_btn.setFixedSize(64, 64)
            icon_btn.setCursor(QtCore.Qt.CursorShape.PointingHandCursor if (not busy and item.status == "pending") else QtCore.Qt.CursorShape.ArrowCursor)
            icon_btn.setToolTip(self.tr_s("edit_icon_tooltip"))
            icon_btn.setEnabled(not busy and item.status == "pending")
            eff_icon = item.effective_icon_path()
            if eff_icon and eff_icon.is_file():
                pix = QtGui.QPixmap(str(eff_icon)).scaled(
                    64, 64, QtCore.Qt.AspectRatioMode.KeepAspectRatioByExpanding, QtCore.Qt.TransformationMode.SmoothTransformation
                )
                icon_btn.setIcon(QtGui.QIcon(pix))
                icon_btn.setIconSize(QtCore.QSize(64, 64))
                icon_btn.setStyleSheet("QPushButton { border:none; padding:0; background:transparent; border-radius:8px; } QPushButton:hover { border:2px solid #2EE6B8; }")
            else:
                icon_btn.setText("N")
                icon_btn.setStyleSheet("QPushButton { background-color:#223244; color:#2EE6B8; font-weight:800; font-size:24px; border:none; border-radius:8px; } QPushButton:hover { border:2px solid #2EE6B8; }")
            icon_btn.clicked.connect(lambda _c=False, i=idx: self._edit_queue_item(i))
            row.addWidget(icon_btn)

            # Details column
            col = QtWidgets.QVBoxLayout()
            col.setSpacing(4)

            top_line = QtWidgets.QHBoxLayout()
            title_lbl = QtWidgets.QLabel(item.effective_title())
            title_lbl.setStyleSheet("font-size:14px; font-weight:700; color:#FFFFFF;")
            top_line.addWidget(title_lbl)

            eff_mode = item.effective_mode()
            fmt_low = str(item.info.get("format", "")).lower()
            is_sw1_direct = eff_mode == "direct" and fmt_low != "nup"
            badge_key = "badge_direct_sw1" if is_sw1_direct else ("badge_direct" if eff_mode == "direct" else "badge_layered")
            badge = QtWidgets.QLabel(self.tr_s(badge_key))
            badge.setObjectName("badgeDirect" if eff_mode == "direct" else "badgeLayered")
            top_line.addWidget(badge)
            top_line.addStretch(1)
            col.addLayout(top_line)

            meta_parts = [
                str(item.info.get("format", "?")).upper(),
                human_size(int(item.info.get("total_bytes", 0))),
            ]
            if int(item.info.get("split_parts", 1)) > 1:
                meta_parts.append(f"{item.info['split_parts']}P")
            tid = str(item.info.get("title_id", ""))
            if tid:
                meta_parts.append(tid)
            reason = str(item.info.get("reason", ""))
            if reason:
                meta_parts.append(self.tr_s(f"reason_{reason}"))
            if item.program_index >= 0:
                meta_parts.append(f"Program #{item.program_index}")
            if item.update_path:
                meta_parts.append(f"{self.tr_s('updates_attached')} {item.update_version}".strip())
            if item.dlc_paths:
                meta_parts.append(self.tr_s("dlcs_attached", n=len(item.dlc_paths)))
            elif int(item.info.get("aoc_count", 0)) > 0:
                meta_parts.append(self.tr_s("dlcs_attached", n=int(item.info["aoc_count"])))
            meta_lbl = QtWidgets.QLabel(" · ".join(meta_parts))
            meta_lbl.setObjectName("mutedText")
            col.addWidget(meta_lbl)

            # Extra hint line (Zstd->LZ4B savings or LayeredFS donor reqs)
            zcnt = int(item.info.get("zstd_large_count", 0))
            if eff_mode == "direct" and zcnt > 0:
                sav_lbl = QtWidgets.QLabel(
                    self.tr_s("zstd_savings", count=zcnt, size=human_size(int(item.info.get("zstd_large_bytes", 0))))
                )
                sav_lbl.setObjectName("savingsText")
                col.addWidget(sav_lbl)
            elif eff_mode == "layeredfs" and item.info.get("donor_reqs"):
                dr_lbl = QtWidgets.QLabel(localize_backend_text(str(item.info["donor_reqs"]), self.lang))
                dr_lbl.setObjectName("mutedText")
                col.addWidget(dr_lbl)

            # Progress + status line
            pbar = QtWidgets.QProgressBar()
            pbar.setRange(0, 100)
            pbar.setValue(int(item.progress))
            pbar.setTextVisible(False)
            pbar.setVisible(item.status in ("working", "done"))
            col.addWidget(pbar)

            status_lbl = QtWidgets.QLabel(self._format_status(item))
            status_color = "#2EE6B8" if item.status == "done" else ("#FFAB7B" if item.status in ("error", "canceled") else "#8FA3B8")
            status_lbl.setStyleSheet(f"font-size:12px; color:{status_color};")
            col.addWidget(status_lbl)

            row.addLayout(col, 1)

            # Right-side mode override + remove button
            right = QtWidgets.QVBoxLayout()
            right.setSpacing(6)
            mode_cb = QtWidgets.QComboBox()
            mode_cb.addItem(self.tr_s("mode_auto"), "auto")
            npdm_info = item.info.get("npdm") if isinstance(item.info.get("npdm"), dict) else {}
            is_32bit = bool(npdm_info.get("valid")) and not bool(npdm_info.get("is_64bit", True))
            if fmt_low == "nup":
                mode_cb.addItem(self.tr_s("mode_direct"), "direct")
            elif fmt_low in ("nsp", "xci", "nsz") and not is_32bit and not item.program_nca:
                mode_cb.addItem(self.tr_s("mode_direct_sw1"), "direct")
            mode_cb.addItem(self.tr_s("mode_layeredfs"), "layeredfs")
            mi = mode_cb.findData(item.mode_override)
            if mi >= 0:
                mode_cb.setCurrentIndex(mi)
            mode_cb.setEnabled(not busy and item.status == "pending")
            mode_cb.currentIndexChanged.connect(lambda _v, i=idx, cb=mode_cb: self._on_mode_override(i, str(cb.currentData())))
            right.addWidget(mode_cb)

            act_row = QtWidgets.QHBoxLayout()
            act_row.setSpacing(6)
            edit_btn = QtWidgets.QPushButton(self.tr_s("edit_btn"))
            edit_btn.setEnabled(not busy and item.status == "pending")
            edit_btn.clicked.connect(lambda _c=False, i=idx: self._edit_queue_item(i))
            act_row.addWidget(edit_btn)

            rm_btn = QtWidgets.QPushButton(self.tr_s("remove"))
            rm_btn.setEnabled(not busy)
            rm_btn.clicked.connect(lambda _c=False, i=idx: self._remove_item(i))
            act_row.addWidget(rm_btn)
            right.addLayout(act_row)
            right.addStretch(1)
            row.addLayout(right)

            self.cards_layout.insertWidget(idx, card)
            self.card_widgets.append({"pbar": pbar, "status": status_lbl, "mode_cb": mode_cb, "edit_btn": edit_btn, "rm_btn": rm_btn})

    def _format_status(self, item: QueueItem) -> str:
        if item.status == "pending":
            return self.tr_s("status_pending")
        if item.status == "working":
            spd = f" · {item.mbps:.1f} MB/s" if item.mbps >= 0.5 else ""
            detail = localize_backend_text(item.status_detail, self.lang)
            return f"{detail} ({item.progress:.0f}%{spd})"
        if item.status == "done":
            return f"{self.tr_s('status_done')} · {item.status_detail}" if item.status_detail else self.tr_s("status_done")
        if item.status == "canceled":
            return self.tr_s("status_canceled")
        return f"{self.tr_s('status_error')}: {localize_backend_text(item.status_detail, self.lang)}"

    def _on_mode_override(self, idx: int, mode: str) -> None:
        if 0 <= idx < len(self.items):
            self.items[idx].mode_override = mode
            self._rebuild_cards()

    def _open_edit_dialog(self, dlg: EditMetadataDialog, on_accept: Callable[[EditMetadataDialog], None]) -> None:
        """Opens EditMetadataDialog non-modally so Wayland external drag-and-drop works reliably."""
        if self._active_edit_dialog is not None:
            self._active_edit_dialog.raise_()
            self._active_edit_dialog.activateWindow()
            return
        self._active_edit_dialog = dlg
        dlg.setWindowModality(QtCore.Qt.WindowModality.NonModal)
        dlg.setAttribute(QtCore.Qt.WidgetAttribute.WA_DeleteOnClose, True)
        cw = self.centralWidget()
        if cw is not None:
            cw.setEnabled(False)

        def _cleanup(result: int) -> None:
            self._active_edit_dialog = None
            if cw is not None:
                cw.setEnabled(True)
            if result == int(QtWidgets.QDialog.DialogCode.Accepted):
                on_accept(dlg)

        dlg.finished.connect(_cleanup)
        dlg.show()
        dlg.raise_()
        dlg.activateWindow()

    def _edit_queue_item(self, idx: int) -> None:
        if not (0 <= idx < len(self.items)):
            return
        item = self.items[idx]
        orig_title = str(item.info.get("title") or item.path.name)
        dlg = EditMetadataDialog(
            self,
            self.tr_s,
            current_title=item.effective_title(),
            original_title=orig_title,
            current_icon=item.effective_icon_path(),
            original_icon=item.icon_path,
            allow_title_edit=(item.effective_mode() == "layeredfs"),
            icon_dir=self.icon_dir,
        )

        def _apply(d: EditMetadataDialog) -> None:
            if item not in self.items:
                return
            if item.effective_mode() == "layeredfs":
                new_title = d.result_title()
                item.custom_title = "" if new_title == orig_title else new_title
            if d.icon_changed:
                item.custom_icon_path = None if d.selected_icon == item.icon_path else d.selected_icon
            self._rebuild_cards()

        self._open_edit_dialog(dlg, _apply)

    def _remove_item(self, idx: int) -> None:
        if 0 <= idx < len(self.items):
            self.items.pop(idx)
            self._rebuild_cards()

    def _clear_done(self) -> None:
        self.items = [it for it in self.items if it.status != "done"]
        self._rebuild_cards()

    def _clear_all(self) -> None:
        if self.install_worker and self.install_worker.isRunning():
            return
        self.items.clear()
        self._rebuild_cards()

    def _start_install(self) -> None:
        sd_text = self.sd_combo.currentText().strip()
        is_mtp = mtp_backend.is_mtp_uri(sd_text)
        if not sd_text or (not is_mtp and not pathlib.Path(sd_text).exists()):
            QtWidgets.QMessageBox.warning(self, self.tr_s("app_title"), self.tr_s("no_sd_warn"))
            return
        jobs = [(i, it) for i, it in enumerate(self.items) if it.status in ("pending", "error", "canceled")]
        if not jobs:
            QtWidgets.QMessageBox.information(self, self.tr_s("app_title"), self.tr_s("queue_empty"))
            return
        for _, it in jobs:
            it.status = "pending"
            it.progress = 0.0
            it.status_detail = ""
        self.start_btn.setEnabled(False)
        self.cancel_btn.setVisible(True)
        self.clear_all_btn.setEnabled(False)

        self.install_worker = InstallWorker(
            self.exe,
            jobs,
            sd_text,
            str(self.fs_combo.currentData()),
            str(self.lz4b_combo.currentData()),
            self.keys_edit.text().strip(),
            str(self.fs_info.get("games_dir", "/switch/flufinx2/input")),
        )
        self.install_worker.item_progress.connect(self._on_install_progress)
        self.install_worker.item_done.connect(self._on_install_item_done)
        self.install_worker.all_finished.connect(self._on_install_all_finished)
        self._rebuild_cards()
        self.install_worker.start()

    def _cancel_install(self) -> None:
        if self.install_worker and self.install_worker.isRunning():
            self.install_worker.request_cancel()

    def _on_install_progress(self, row_idx: int, stage: str, pct: float, mbps: float) -> None:
        if 0 <= row_idx < len(self.items):
            it = self.items[row_idx]
            it.status = "working"
            it.status_detail = stage
            it.progress = pct
            it.mbps = mbps
            if row_idx < len(self.card_widgets):
                cw = self.card_widgets[row_idx]
                cw["pbar"].setVisible(True)
                cw["pbar"].setValue(int(pct))
                cw["status"].setText(self._format_status(it))
                cw["status"].setStyleSheet("font-size:12px; color:#2EE6B8;")

    def _on_install_item_done(self, row_idx: int, ok: bool, detail: str, payload: dict[str, Any]) -> None:
        if 0 <= row_idx < len(self.items):
            it = self.items[row_idx]
            if ok:
                it.status = "done"
                it.progress = 100.0
                out_p = str(payload.get("output_path", ""))
                rep = int(payload.get("repacked_files", 0))
                extra = f" (LZ4B: {rep})" if rep > 0 else ""
                it.status_detail = f"{out_p}{extra}"
            elif detail == "canceled":
                it.status = "canceled"
                it.status_detail = ""
            else:
                it.status = "error"
                it.status_detail = detail
            self._rebuild_cards()

    def _on_install_all_finished(self, ok_count: int, _fail_count: int) -> None:
        self.start_btn.setEnabled(True)
        self.cancel_btn.setVisible(False)
        self.clear_all_btn.setEnabled(True)
        self.installed_summary = None
        self.installed_scanned_target = ""
        self._on_sd_changed(self.sd_combo.currentText())
        self._rebuild_cards()
        if ok_count > 0:
            QtWidgets.QMessageBox.information(self, self.tr_s("app_title"), self.tr_s("all_done_msg", ok=ok_count))

    # --- Installed Games tab handlers ---

    def _on_tab_changed(self, idx: int) -> None:
        if idx == 1:
            target = self.sd_combo.currentText().strip()
            if target and target != self.installed_scanned_target:
                self._scan_installed_games()
            else:
                self._rebuild_installed_cards()

    def _scan_installed_games(self) -> None:
        target = self.sd_combo.currentText().strip()
        is_mtp = mtp_backend.is_mtp_uri(target)
        if not target or (not is_mtp and not pathlib.Path(target).exists()):
            self.installed_summary = None
            self.installed_scanned_target = ""
            self._rebuild_installed_cards()
            return
        if self.scan_worker and self.scan_worker.isRunning():
            return
        if self.uninstall_worker and self.uninstall_worker.isRunning():
            return
        self.inst_refresh_btn.setEnabled(False)
        self.inst_status_lbl.setText(self.tr_s("inst_scanning"))
        self.inst_status_lbl.setVisible(True)
        self.inst_pbar.setRange(0, 0)
        self.inst_pbar.setVisible(True)
        self.scan_worker = InstalledScanWorker(target, self.exe, self.icon_dir)
        self.scan_worker.status.connect(lambda s: self.inst_status_lbl.setText(f"{self.tr_s('inst_scanning')} ({s})"))
        self.scan_worker.finished_scan.connect(self._on_installed_scan_finished)
        self.scan_worker.start()

    def _on_installed_scan_finished(self, summary: object, err: str) -> None:
        self.inst_refresh_btn.setEnabled(True)
        self.inst_pbar.setVisible(False)
        if err or summary is None:
            self.inst_status_lbl.setText(f"{self.tr_s('status_error')}: {err}")
            self.inst_status_lbl.setVisible(True)
            return
        self.inst_status_lbl.setVisible(False)
        self.installed_summary = summary  # type: ignore[assignment]
        self.installed_scanned_target = self.sd_combo.currentText().strip()
        # Refresh SD storage capacity readout too (e.g. after external or in-app deletions)
        target = self.installed_scanned_target
        if mtp_backend.is_mtp_uri(target) and self.fs_info.get("is_mtp"):
            tot, fr = mtp_backend.get_mtp_storage_space(target)
            if tot > 0:
                self.fs_info["total_bytes"] = tot
                self.fs_info["free_bytes"] = fr
                self._update_sd_status_ui()
        self._rebuild_installed_cards()

    def _rebuild_installed_cards(self) -> None:
        while self.inst_layout.count() > 1:
            child = self.inst_layout.takeAt(0)
            w = child.widget()
            if w:
                w.setParent(None)
                w.deleteLater()

        summary = self.installed_summary
        if summary is None:
            self.inst_summary_lbl.setText("")
            empty = QtWidgets.QLabel(self.tr_s("inst_select_sd"))
            empty.setObjectName("mutedText")
            empty.setAlignment(QtCore.Qt.AlignmentFlag.AlignCenter)
            empty.setContentsMargins(0, 36, 0, 36)
            self.inst_layout.insertWidget(0, empty)
            return

        mode_filter = str(self.inst_filter_combo.currentData() or "all")
        query = self.inst_search_edit.text().strip().lower()
        filtered: list[sd_manager.InstalledGame] = []
        for g in summary.games:
            if mode_filter != "all" and g.mode != mode_filter:
                continue
            if query:
                hay = f"{g.title} {g.title_id} {g.primary_rel} {g.publisher}".lower()
                if query not in hay:
                    continue
            filtered.append(g)

        sum_txt = self.tr_s("inst_summary", n=len(filtered), size=human_size(sum(g.size_bytes + g.exclusive_cache_bytes for g in filtered)))
        if summary.content_cache_count > 0:
            sum_txt += self.tr_s("inst_cache_note", n=summary.content_cache_count)
        self.inst_summary_lbl.setText(sum_txt)

        if not filtered:
            empty = QtWidgets.QLabel(self.tr_s("inst_empty"))
            empty.setObjectName("mutedText")
            empty.setAlignment(QtCore.Qt.AlignmentFlag.AlignCenter)
            empty.setContentsMargins(0, 36, 0, 36)
            self.inst_layout.insertWidget(0, empty)
            return

        busy = bool(
            (self.uninstall_worker and self.uninstall_worker.isRunning())
            or (self.meta_worker and self.meta_worker.isRunning())
            or (self.install_worker and self.install_worker.isRunning())
        )
        for idx, g in enumerate(filtered):
            card = QtWidgets.QFrame()
            card.setObjectName("gameCard")
            row = QtWidgets.QHBoxLayout(card)
            row.setContentsMargins(12, 10, 12, 10)
            row.setSpacing(12)

            can_edit = bool(g.title_id) and (g.mode == "layeredfs" or g.mode == "direct")
            icon_btn = QtWidgets.QPushButton()
            icon_btn.setFixedSize(64, 64)
            icon_btn.setCursor(QtCore.Qt.CursorShape.PointingHandCursor if (not busy and can_edit) else QtCore.Qt.CursorShape.ArrowCursor)
            icon_btn.setToolTip(self.tr_s("edit_icon_tooltip"))
            icon_btn.setEnabled(not busy and can_edit)
            if g.icon_path and g.icon_path.is_file():
                pix = QtGui.QPixmap(str(g.icon_path)).scaled(
                    64, 64, QtCore.Qt.AspectRatioMode.KeepAspectRatioByExpanding, QtCore.Qt.TransformationMode.SmoothTransformation
                )
                icon_btn.setIcon(QtGui.QIcon(pix))
                icon_btn.setIconSize(QtCore.QSize(64, 64))
                icon_btn.setStyleSheet("QPushButton { border:none; padding:0; background:transparent; border-radius:8px; } QPushButton:hover { border:2px solid #2EE6B8; }")
            else:
                icon_btn.setText("N")
                icon_btn.setStyleSheet("QPushButton { background-color:#223244; color:#2EE6B8; font-weight:800; font-size:24px; border:none; border-radius:8px; } QPushButton:hover { border:2px solid #2EE6B8; }")
            icon_btn.clicked.connect(lambda _=False, game=g: self._edit_installed_game(game))
            row.addWidget(icon_btn)

            col = QtWidgets.QVBoxLayout()
            col.setSpacing(4)

            top_line = QtWidgets.QHBoxLayout()
            top_line.setSpacing(6)
            title_lbl = QtWidgets.QLabel(g.title)
            title_lbl.setStyleSheet("font-size:14px; font-weight:700; color:#FFFFFF;")
            top_line.addWidget(title_lbl)

            inst_badge_key = (
                "badge_direct_sw1"
                if (g.mode == "direct" and g.platform == "sw1")
                else ("badge_direct" if g.mode == "direct" else "badge_layered")
            )
            badge = QtWidgets.QLabel(self.tr_s(inst_badge_key))
            badge.setObjectName("badgeDirect" if g.mode == "direct" else "badgeLayered")
            top_line.addWidget(badge)

            if g.is_lz4b:
                lz_b = QtWidgets.QLabel(self.tr_s("inst_lz4b_badge"))
                lz_b.setObjectName("badgeLz4b")
                top_line.addWidget(lz_b)
            if g.has_save:
                sv_b = QtWidgets.QLabel(self.tr_s("inst_save_badge"))
                sv_b.setObjectName("badgeSave")
                top_line.addWidget(sv_b)
            if g.active_in_donor:
                dn_b = QtWidgets.QLabel(self.tr_s("inst_donor_badge"))
                dn_b.setObjectName("badgeWarn")
                top_line.addWidget(dn_b)
            top_line.addStretch(1)
            col.addLayout(top_line)

            meta_parts: list[str] = []
            if g.title_id:
                meta_parts.append(g.title_id)
            if g.version:
                meta_parts.append(f"v{g.version}")
            if g.size_bytes > 0:
                meta_parts.append(human_size(g.size_bytes))
            if g.split_parts > 1:
                meta_parts.append(f"{g.split_parts}P")
            if g.dlc_count > 0:
                meta_parts.append(self.tr_s("dlcs_attached", n=g.dlc_count))
            if g.exclusive_cache_count > 0:
                meta_parts.append(self.tr_s("inst_cache_excl", n=g.exclusive_cache_count, size=human_size(g.exclusive_cache_bytes)))
            meta_lbl = QtWidgets.QLabel(" · ".join(meta_parts))
            meta_lbl.setObjectName("mutedText")
            col.addWidget(meta_lbl)

            path_lbl = QtWidgets.QLabel(f"/{g.primary_rel}")
            path_lbl.setStyleSheet("font-size:11px; color:#6D839B;")
            col.addWidget(path_lbl)

            row.addLayout(col, 1)

            inst_btns = QtWidgets.QHBoxLayout()
            inst_btns.setSpacing(6)
            edit_btn = QtWidgets.QPushButton(self.tr_s("edit_btn"))
            edit_btn.setEnabled(not busy and can_edit)
            edit_btn.clicked.connect(lambda _=False, game=g: self._edit_installed_game(game))
            inst_btns.addWidget(edit_btn)

            del_btn = QtWidgets.QPushButton(self.tr_s("inst_delete"))
            del_btn.setObjectName("dangerBtn")
            if g.blocked_reason == "donor_saves_active":
                del_btn.setEnabled(False)
                del_btn.setToolTip(self.tr_s("inst_blocked_donor_saves"))
            else:
                del_btn.setEnabled(not busy)
                del_btn.clicked.connect(lambda _=False, game=g: self._confirm_delete_installed(game))
            inst_btns.addWidget(del_btn)
            row.addLayout(inst_btns)

            self.inst_layout.insertWidget(idx, card)

    def _edit_installed_game(self, game: sd_manager.InstalledGame) -> None:
        if not game.title_id:
            return
        dlg = EditMetadataDialog(
            self,
            self.tr_s,
            current_title=game.title,
            original_title=game.title,
            current_icon=game.icon_path,
            original_icon=game.icon_path,
            allow_title_edit=(game.mode == "layeredfs"),
            icon_dir=self.icon_dir,
        )

        def _apply(d: EditMetadataDialog) -> None:
            new_title = d.result_title() if game.mode == "layeredfs" else None
            if new_title == game.title:
                new_title = None
            new_icon_bytes: bytes | None = None
            if d.icon_changed and d.selected_icon and d.selected_icon.is_file():
                new_icon_bytes = d.selected_icon.read_bytes()
            if new_title is None and new_icon_bytes is None:
                return

            target = self.sd_combo.currentText().strip()
            self.inst_refresh_btn.setEnabled(False)
            self.inst_status_lbl.setText(self.tr_s("edit_saving", title=game.title))
            self.inst_status_lbl.setVisible(True)
            self.inst_pbar.setRange(0, 0)
            self.inst_pbar.setVisible(True)
            self.meta_worker = MetadataUpdateWorker(target, game, self.icon_dir, new_title, new_icon_bytes)
            self.meta_worker.finished_update.connect(self._on_metadata_updated)
            self._rebuild_installed_cards()
            self.meta_worker.start()

        self._open_edit_dialog(dlg, _apply)

    def _on_metadata_updated(self, ok: bool, err: str, _game: object) -> None:
        self.inst_pbar.setVisible(False)
        self.inst_refresh_btn.setEnabled(True)
        if not ok:
            self.inst_status_lbl.setText(f"{self.tr_s('status_error')}: {err}")
            self.inst_status_lbl.setVisible(True)
            QtWidgets.QMessageBox.critical(self, self.tr_s("status_error"), err)
            self._rebuild_installed_cards()
            return
        self.inst_status_lbl.setVisible(False)
        self._rebuild_installed_cards()
        QtWidgets.QMessageBox.information(self, self.tr_s("app_title"), self.tr_s("edit_saved_msg"))

    def _confirm_delete_installed(self, game: sd_manager.InstalledGame) -> None:
        if not game.delete_paths:
            return
        total_sz = game.size_bytes + game.exclusive_cache_bytes
        del_lines = "\n".join(f"  • /{p}" for p in game.delete_paths[:12])
        if len(game.delete_paths) > 12:
            del_lines += f"\n  • (+{len(game.delete_paths) - 12}…)"
        if game.preserved_saves:
            save_lines = "\n".join(f"  • /{p}" for p in game.preserved_saves)
            save_note = self.tr_s("inst_confirm_saves_kept", save_list=save_lines)
        else:
            save_note = self.tr_s("inst_confirm_no_saves")

        body = self.tr_s(
            "inst_confirm_body",
            title=game.title,
            size=human_size(total_sz) if total_sz > 0 else "?",
            del_list=del_lines,
            save_note=save_note,
        )
        ans = QtWidgets.QMessageBox.question(
            self,
            self.tr_s("inst_confirm_title"),
            body,
            QtWidgets.QMessageBox.StandardButton.Yes | QtWidgets.QMessageBox.StandardButton.No,
            QtWidgets.QMessageBox.StandardButton.No,
        )
        if ans != QtWidgets.QMessageBox.StandardButton.Yes:
            return

        target = self.sd_combo.currentText().strip()
        self.inst_refresh_btn.setEnabled(False)
        self.inst_status_lbl.setText(self.tr_s("inst_deleting", title=game.title))
        self.inst_status_lbl.setVisible(True)
        self.inst_pbar.setRange(0, max(1, len(game.delete_paths)))
        self.inst_pbar.setValue(0)
        self.inst_pbar.setVisible(True)
        self.uninstall_worker = UninstallWorker(target, game)
        self.uninstall_worker.progress.connect(self._on_uninstall_progress)
        self.uninstall_worker.finished_uninstall.connect(self._on_uninstall_finished)
        self._rebuild_installed_cards()
        self.uninstall_worker.start()

    def _on_uninstall_progress(self, rel_path: str, done: int, total: int) -> None:
        self.inst_pbar.setRange(0, max(1, total))
        self.inst_pbar.setValue(done)
        self.inst_status_lbl.setText(f"{self.tr_s('inst_delete')}: /{rel_path}")

    def _on_uninstall_finished(self, ok: bool, err: str, game: object) -> None:
        self.inst_pbar.setVisible(False)
        self.inst_refresh_btn.setEnabled(True)
        g = game if isinstance(game, sd_manager.InstalledGame) else None
        if not ok:
            self.inst_status_lbl.setText(f"{self.tr_s('status_error')}: {err}")
            self.inst_status_lbl.setVisible(True)
            QtWidgets.QMessageBox.critical(self, self.tr_s("status_error"), err)
            self._rebuild_installed_cards()
            return
        self.inst_status_lbl.setVisible(False)
        self.installed_summary = None
        self.installed_scanned_target = ""
        self._on_sd_changed(self.sd_combo.currentText())
        if g is not None:
            QtWidgets.QMessageBox.information(self, self.tr_s("app_title"), self.tr_s("inst_deleted_msg", title=g.title))
        self._scan_installed_games()


def main() -> int:
    exe = build_pc_tool.build()
    app = QtWidgets.QApplication(sys.argv)
    app.setApplicationName("FluFiNX2 PC Prep")
    win = MainWindow(exe)
    # Allow passing files/folders directly via CLI / OS drag-onto-script
    cli_paths = [pathlib.Path(a) for a in sys.argv[1:] if pathlib.Path(a).exists()]
    win.show()
    if cli_paths:
        QtCore.QTimer.singleShot(100, lambda: win.add_paths(cli_paths))
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
