# Exemplo: blink no ESP32 depurado com DirtyJTAG

Projeto ESP-IDF mínimo que pisca o LED no GPIO2 escrevendo direto nos
registradores de GPIO. Serve para testar o driver `dirtyjtag` com o GDB.

Instruções completas, comandos do GDB e problemas conhecidos:
[`README-dirtyJtag.md`](../../README-dirtyJtag.md), na raiz do repositório.

```sh
idf.py build
idf.py -p <porta-serial> flash

# terminal 1 (a partir do diretório de instalação do OpenOCD)
./bin/openocd -c "set _ONLYCPU 1" -c "set ESP_FLASH_SIZE 0" \
    -c "gdb port 3334" -c "telnet port 4445" -c "tcl port 6667" \
    -f interface/dirtyjtag.cfg -c "transport select jtag" -f target/esp32.cfg

# terminal 2 (nesta pasta)
xtensa-esp32-elf-gdb -x gdbinit build/blink.elf
```

Arquivos:

| Arquivo | Conteúdo |
|---|---|
| `main/blink_main.c` | o programa |
| `sdkconfig.defaults` | alvo `esp32` e otimização `-Og` para depuração |
| `gdbinit` | conecta na porta 3334, reinicia o chip e tenta parar em `app_main` (nos testes, o breakpoint se perdeu no reset; ver "Comportamentos observados" no README principal) |
