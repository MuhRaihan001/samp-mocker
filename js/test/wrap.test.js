const { SampMockClient, P } = require('../client');

describe("Run Public Function", () => {
  let client;

  beforeAll(async () => {
    client = new SampMockClient();
    await client.connect();
  });

  afterAll(() => {
    client.close();
  });

  beforeEach(async () => {
    await client.resetMocks();
  });

  test("Function dengan 'return;' kosong harus balikin implicit return value (0)", async () => {
    const params = [P.int(42)];
    const result = await client.invoke("TestJest", params);

    expect(result.ok).toBe(true);
    expect(result.name).toBe("TestJest");
    expect(result.return).toBe(0);
  });
});
