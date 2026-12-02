# Certificates of the TLS integration tests

Test material only: the private key is public, and nothing but these tests may trust `ca.pem`.

- `ca.pem`: a root, ECDSA P-256. Its key was discarded once `server.pem` was signed.
- `server.pem`, `server.key`: the server's certificate, RSA 2048, for `127.0.0.1` and `localhost`,
  signed by `ca.pem`.

Both are valid for 100 years. To make new ones (the root changes too):

```sh
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout ca.key -out ca.pem \
  -days 36500 -subj "/CN=cppmcache test CA" \
  -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign"
openssl req -newkey rsa:2048 -nodes -keyout server.key -out server.csr -subj "/CN=localhost"
printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=IP:127.0.0.1,DNS:localhost\n' > server.ext
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -out server.pem -days 36500 -extfile server.ext
rm ca.key server.csr server.ext
```
