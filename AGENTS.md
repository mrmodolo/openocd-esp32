# AGENTS.md

Instruções para agentes de código (LLMs) que trabalham neste repositório.
Detalhes, exemplos e histórico de problemas: `README-dirtyJtag.md`.

## O que é este repositório

Fork de [espressif/openocd-esp32](https://github.com/espressif/openocd-esp32)
com um driver para adaptadores JTAG DirtyJTAG (VID:PID `1209:C0CA`). Testado
com um Raspberry Pi Pico rodando
[pico-dirtyJtag](https://github.com/phdussud/pico-dirtyJtag/) e um ESP32.

- Branch `dirtyjtag` (padrão): o driver e a documentação.
- Branch `master`: igual ao `master` da Espressif. Não faça commits nele.
- Remote `origin`: Espressif. Remote `fork`: este fork.

## Onde estão as peças

| Caminho | Conteúdo |
|---|---|
| `src/jtag/drivers/dirtyjtag.c` | o driver |
| `tcl/interface/dirtyjtag.cfg` | configuração da interface |
| `configure.ac`, `src/jtag/drivers/Makefile.am` | registro no autotools (`--enable-dirtyjtag`) |
| `src/jtag/drivers/CMakeLists.txt`, `cmake/BuildOptions.cmake`, `cmake/config.h.in`, `cmake/configure.cmake` | registro no CMake (`BUILD_DIRTYJTAG`) |
| `src/jtag/interface.h`, `src/jtag/interfaces.c` | declaração e lista de drivers (ordem alfabética) |
| `README-dirtyJtag.md` | documentação completa |
| `contrib/dirtyjtag-example/` | projeto ESP-IDF `blink` usado nos testes |

O protocolo do adaptador está no firmware DirtyJTAG (`src/cmd.c`), resumido em
`README-dirtyJtag.md`, seção "Protocolo".

## Compilar

Use autotools. O CMake deste projeto fixa `/usr/local` no binário (caminho dos
scripts e destino do `install`), mesmo com `CMAKE_INSTALL_PREFIX`.

```sh
./bootstrap
mkdir -p ../build-openocd && cd ../build-openocd
../openocd-esp32/configure --prefix=$HOME/opt/openocd-dirtyJtag --enable-dirtyjtag
make -j$(nproc)
```

O build usa `-Werror`. Para rodar sem instalar, passe os scripts com
`-s <repo>/tcl`.

## Verificar uma mudança

1. Estilo: `tools/scripts/checkpatch.pl --no-tree -f src/jtag/drivers/dirtyjtag.c`.
   O único erro esperado é `CAMELCASE: <PRIu32>`, um falso positivo.
2. Compilação sem avisos.
3. Com hardware ligado, teste rápido (roda e sai):

```sh
openocd -c "set _ONLYCPU 1" -c "set ESP_FLASH_SIZE 0" \
    -f interface/dirtyjtag.cfg -c "transport select jtag" \
    -f target/esp32.cfg -c "init; halt; shutdown"
```

Resultado esperado: IDCODE `0x120034e5` e `Target halted`. Sem hardware, só os
passos 1 e 2 são possíveis. Diga isso ao relatar o resultado.

## Armadilhas conhecidas

- `transport select jtag` só funciona **depois** de `-f interface/dirtyjtag.cfg`.
  Antes dele: `Debug adapter doesn't support any transports?`.
- A variável para usar um só núcleo é `_ONLYCPU`, não `ESP32_ONLYCPU`. Sem ela,
  `esp32.cpu1` falha com `Unexpected OCD_ID = 00000000` no hardware testado.
- Ao conectar o GDB, a sondagem de flash leva alguns segundos e dessincroniza o
  protocolo (`Remote replied unexpectedly to 'vMustReplyEmpty'`). Use
  `set ESP_FLASH_SIZE 0` e, no GDB, `set remotetimeout 20`.
- Use `xtensa-esp32-elf-gdb`. O `xtensa-esp-elf-gdb-no-python` falha com
  `Remote 'g' packet reply is too long`.
- Com `ESP_FLASH_SIZE 0` só há breakpoints de hardware (2 no ESP32): `hbreak`
  ou `thb`, nunca `break`. `thb` é temporário.
- O `Makefile.am` da raiz foi alterado para que o `make install` grave a versão
  certa em `share/openocd/scripts/target/esp_version.cfg` mesmo com o build
  fora do repositório (`guess-rev.sh $(srcdir)`). Não reverta essa mudança.
  O hook também gera `tcl/target/esp_version.cfg`, ignorado pelo git.
- Velocidade máxima aceita pelo driver: 1500 kHz (limite do firmware STM32).

## Regras

- Mantenha o aviso de copyright de Jean THOMAS no cabeçalho do driver. O driver
  deriva de [jeanthom/openocd-dirtyjtag](https://github.com/jeanthom/openocd-dirtyjtag)
  (commit `569944a0`), sob GPL-2.0-or-later.
- Siga o estilo do OpenOCD: tabs, `// SPDX-License-Identifier` na primeira
  linha, `BIT(n)` em vez de `1 << n`, mensagens de commit no formato
  `area/subarea: resumo`.
- Para trazer atualizações da Espressif, faça rebase do `dirtyjtag` sobre
  `origin/master` e envie com `git push --force-with-lease fork dirtyjtag`.
  Confirme com o dono do repositório antes de qualquer push forçado.
- Ao mudar o comportamento do driver ou descobrir um problema novo, atualize
  `README-dirtyJtag.md` (seções "Problemas encontrados" e "O que foi testado").
  Registre só o que foi de fato testado.
- Não coloque no repositório caminhos da máquina do usuário nem segredos.
